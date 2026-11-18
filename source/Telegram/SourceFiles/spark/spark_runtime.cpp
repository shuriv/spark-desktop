#include "spark/spark_runtime.h"

#include "spark/features/ghost_mode_controller.h"
#include "spark/features/spark_power_tools.h"
#include "spark/spark_async.h"
#include "spark/spark_host.h"
#include "spark/spark_host_adapter.h"
#include "spark/spark_i18n.h"
#include "spark/spark_settings.h"
#include "spark/storage/spark_database.h"
#include "spark/ai/spark_ai_engine.h"
#include "spark/plugins/spark_plugin_engine.h"
#include "spark/plugins/spark_python_modules.h"
#include "apiwrap.h"
#include "base/timer.h"
#include "base/unixtime.h"
#include "base/weak_ptr.h"
#include "core/application.h"
#include "data/data_channel.h"
#include "data/data_peer.h"
#include "data/data_session.h"
#include "data/data_user.h"
#include "history/history.h"
#include "history/history_item.h"
#include "main/main_session.h"
#include "ui/toast/toast.h"
#include "window/notifications_manager.h"

#include <algorithm>
#include <cstdint>
#include <map>
#include <vector>
#include <QtWidgets/QApplication>
#include <QtWidgets/QWidget>
#include <crl/crl_on_main.h>
#include <rpl/rpl.h>

namespace Spark {
namespace {

constexpr auto kPowerTimerIntervalMs = crl::time(4000);

struct RuntimeState {
	std::map<AccountId, int> sessions;
	std::map<AccountId, base::weak_ptr<Main::Session>> sessionPtrs;
	rpl::lifetime locks;
	base::Timer powerTimer;
	AsyncQueue storage;
};

RuntimeState &state() {
	static RuntimeState result;
	return result;
}

void applyLoadedGhostStateOnMain(
		not_null<Main::Session*> session,
		AccountId accountId,
		const std::vector<ReadState> &readStates,
		const std::vector<StoryRead> &storyReads) {
	if (!hasHost(accountId) || SparkSettings::streamerMode()) {
		return;
	}
	for (const auto &readState : readStates) {
		if (!readState.peerId) {
			continue;
		}
		if (readState.localReadInboxMaxId > Storage::getLocalReadMaxId(
				accountId,
				readState.peerId,
				readState.topicRootId)) {
			Storage::setLocalReadMaxId(
				accountId,
				readState.peerId,
				readState.topicRootId,
				readState.localReadInboxMaxId);
		}
		const auto effective = readState.effectiveReadMaxId();
		if (effective <= 0) {
			continue;
		}
		const auto history = (readState.topicRootId == kNoTopic)
			? session->data().historyLoaded(::PeerId(readState.peerId))
			: nullptr;
		const auto serverMax = history
			? std::max(
				readState.serverReadInboxMaxId,
				static_cast<MsgId>(history->inboxReadTillId().bare))
			: readState.serverReadInboxMaxId;
		GhostModeController::instance().reconcileDialog(
			accountId,
			readState.peerId,
			readState.topicRootId,
			serverMax);
		if (readState.localReadInboxMaxId > serverMax) {
			host(accountId).applyLocalGhostReadTill(
				readState.peerId,
				readState.topicRootId,
				effective);
			if (history) {
				const auto tillId = ::MsgId(effective);
				auto stillUnread = 0;
				if (const auto local = history->countStillUnreadLocal(
						tillId)) {
					stillUnread = *local;
				} else if (const auto last = history->lastMessage()) {
					if (last->id > tillId && history->unreadCountKnown()) {
						stillUnread = std::clamp(
							history->unreadCount(),
							0,
							int(last->id.bare - effective));
					}
				} else if (const auto chatMsg = history->chatListMessage()) {
					if (chatMsg->id > tillId && history->unreadCountKnown()) {
						stillUnread = std::clamp(
							history->unreadCount(),
							0,
							int(chatMsg->id.bare - effective));
					}
				}
				history->setInboxReadTill(tillId);
				if (history->folderKnown()) {
					history->setUnreadCount(stillUnread);
				}
				if (!stillUnread && history->unreadMark()) {
					history->setUnreadMark(false);
				}
				history->updateChatListEntry();
				Core::App().notifications().clearIncomingFromHistory(history);
			}
		}
	}
	for (const auto &read : storyReads) {
		if (read.peerId && read.maxStoryId > 0) {
			host(accountId).setStoryViewed(read.peerId, read.maxStoryId);
		}
	}
}

void scheduleSessionReconcile(Main::Session *session) {
	if (!session) {
		return;
	}
	const auto accountId = static_cast<AccountId>(session->userId().bare);
	if (!accountId) {
		return;
	}
	const auto sessionWeak = base::make_weak(session);
	state().storage.post([sessionWeak, accountId] {
		auto readStates = Storage::allReadStates(accountId);
		auto storyReads = Storage::allStoryReads(accountId);
		crl::on_main(sessionWeak, [
			sessionWeak,
			accountId,
			readStates = std::move(readStates),
			storyReads = std::move(storyReads)
		] {
			if (const auto strong = sessionWeak.get()) {
				applyLoadedGhostStateOnMain(
					strong,
					accountId,
					readStates,
					storyReads);
			}
		});
	});
}

void scheduleAllSessionsReconcile() {
	for (const auto &[accountId, weak] : state().sessionPtrs) {
		if (const auto session = weak.get()) {
			scheduleSessionReconcile(session);
		}
	}
}

void refreshFilteredHistoriesOnMain() {
	for (const auto &[accountId, weak] : state().sessionPtrs) {
		const auto session = weak.get();
		if (!session) {
			continue;
		}
		const auto refresh = [&](not_null<PeerData*> peer) {
			if (const auto history = session->data().historyLoaded(peer)) {
				history->forceFullResize();
				history->updateChatListEntry();
				session->data().notifyHistoryChangeDelayed(history);
			}
		};
		session->data().enumerateUsers([&](not_null<UserData*> user) {
			refresh(user);
		});
		session->data().enumerateGroups([&](not_null<PeerData*> peer) {
			refresh(peer);
		});
		session->data().enumerateBroadcasts([&](not_null<ChannelData*> channel) {
			refresh(channel);
		});
		session->data().sendHistoryChangeNotifications();
	}
}

void powerTimerTick() {
	auto &runtime = state();
	if (!Core::App().passcodeLocked() && !SparkSettings::streamerMode()) {
		const auto now = static_cast<std::int64_t>(base::unixtime::now());
		if (PowerTools::hasDueReminders(now)) {
			runtime.storage.post([now] {
				auto due = PowerTools::popDueReminders(now);
				if (due.empty()) {
					return;
				}
				crl::on_main([due = std::move(due)] {
					if (Core::App().passcodeLocked()
						|| SparkSettings::streamerMode()) {
						return;
					}
					for (const auto &entry : due) {
						::Ui::Toast::Show(
							Spark::Tr(
								"\u23F0 Reminder \u00B7 ",
								"\u23F0 Напоминание \u00B7 ",
								"\u23F0 Erinnerung \u00B7 ")
								+ entry.peerName
								+ u": "_q
								+ entry.previewText);
					}
				});
			});
		}
	}

	if (!SparkSettings::streamerMode()) {
		for (const auto &[accountId, peerId, mode]
			: PowerTools::activePersistentActivities()) {
			if (mode == PersistentActivityMode::Off) {
				continue;
			}
			if (GhostModeController::instance().shouldSuppressTyping(
					accountId,
					peerId) == GhostModeController::Suppress::Network) {
				continue;
			}
			const auto found = runtime.sessionPtrs.find(accountId);
			if (found == runtime.sessionPtrs.end()) {
				continue;
			}
			const auto session = found->second.get();
			if (!session) {
				continue;
			}
			const auto peer = session->data().peerLoaded(::PeerId(peerId));
			if (!peer
				|| peer->isSelf()
				|| (peer->isChannel() && !peer->isMegagroup())) {
				continue;
			}
			const auto action = [&]() -> MTPsendMessageAction {
				switch (mode) {
				case PersistentActivityMode::Typing:
					return MTP_sendMessageTypingAction();
				case PersistentActivityMode::RecordingVoice:
					return MTP_sendMessageRecordAudioAction();
				case PersistentActivityMode::UploadingDocument:
					return MTP_sendMessageUploadDocumentAction(MTP_int(0));
				case PersistentActivityMode::PlayingGame:
					return MTP_sendMessageGamePlayAction();
				case PersistentActivityMode::Off:
					return MTP_sendMessageTypingAction();
				}
				return MTP_sendMessageTypingAction();
			}();
			session->api().request(MTPmessages_SetTyping(
				MTP_flags(MTPmessages_SetTyping::Flag(0)),
				peer->input(),
				MTP_int(0),
				action
			)).send();
		}
	}
}

}

void sessionStarted(Main::Session *session) {
	if (!session) {
		return;
	}
	attachAccountHost(session);
	const auto accountId = static_cast<AccountId>(session->userId().bare);
	Plugins::PythonEngine::instance().accountAttached(accountId);
	auto &runtime = state();
	const auto first = runtime.sessions.empty();
	++runtime.sessions[accountId];
	runtime.sessionPtrs[accountId] = base::make_weak(session);
	Ai::Engine::instance().start();
	if (first) {
		Core::App().passcodeLockChanges() | rpl::on_next([](bool locked) {
			auto &runtime = state();
			if (locked) {
				Ai::Engine::instance().cancelAll();
				StorageQueue::instance().prepareSuspend();
				MemorySnapshotCache::instance().clear();
				runtime.storage.post([] { StorageQueue::instance().unmount(); });
			} else if (!SparkSettings::streamerMode()) {
				runtime.storage.post([] {
					StorageQueue::instance().remount();
					PowerTools::reloadFromDatabase();
				});
				scheduleAllSessionsReconcile();
			}
		}, runtime.locks);
		PowerTools::filterRulesChanged() | rpl::on_next([] {
			crl::on_main([] {
				refreshFilteredHistoriesOnMain();
			});
		}, runtime.locks);
		runtime.powerTimer.setCallback([] {
			powerTimerTick();
		});
		runtime.powerTimer.callEach(kPowerTimerIntervalMs);
		if (!Core::App().passcodeLocked() && !SparkSettings::streamerMode()) {
			StorageQueue::instance().prepareStart();
			runtime.storage.post([] { StorageQueue::instance().start(); });
		}
		Plugins::PythonEngine::instance().requestStart();
	}
	if (!Core::App().passcodeLocked() && !SparkSettings::streamerMode()) {
		runtime.storage.post([] { PowerTools::ensureLoaded(); });
		scheduleSessionReconcile(session);
	}
}

void privacyModeChanged(bool active) {
	auto &runtime = state();
	if (active) {
		for (const auto widget : QApplication::topLevelWidgets()) {
			if (widget->property("sparkSensitiveOverlay").toBool()) { widget->close(); }
		}
	}
	for (const auto &[accountId, count] : runtime.sessions) {
		host(accountId).blurSensitiveChats(active);
		host(accountId).setSparkMenusVisible(!active);
		host(accountId).setStreamerOverlaysVisible(active);
	}
	if (active) {
		Ai::Engine::instance().cancelAll();
		StorageQueue::instance().prepareSuspend();
		MemorySnapshotCache::instance().clear();
		runtime.storage.post([] { StorageQueue::instance().unmount(); });
	} else if (!Core::App().passcodeLocked()) {
		Ai::Engine::instance().start();
		runtime.storage.post([] {
			StorageQueue::instance().remount();
			PowerTools::reloadFromDatabase();
		});
		scheduleAllSessionsReconcile();
	}
}

void sessionFinished(AccountId accountId) {
	Ai::Engine::instance().cancelAccount(accountId);
	Plugins::PythonEngine::instance().accountDetached(accountId);
	detachAccountHost(accountId);
	auto &runtime = state();
	const auto found = runtime.sessions.find(accountId);
	if (found == runtime.sessions.end()) {
		return;
	}
	if (--found->second > 0) {
		return;
	}
	PowerTools::clearPersistentActivitiesForAccount(accountId);
	runtime.sessions.erase(found);
	runtime.sessionPtrs.erase(accountId);
	if (!runtime.sessions.empty()) {
		return;
	}
	runtime.powerTimer.cancel();
	runtime.locks.destroy();
	Plugins::PythonEngine::instance().stop();
	runtime.storage.post([] { StorageQueue::instance().stop(); });
	runtime.storage.drain();
	MemorySnapshotCache::instance().clear();
	Ai::Engine::instance().stop();
}

}
