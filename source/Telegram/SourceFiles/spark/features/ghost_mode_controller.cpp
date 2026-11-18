#include "spark/features/ghost_mode_controller.h"

#include "spark/spark_host.h"
#include "spark/storage/spark_database.h"

#include <QtCore/QString>
#include <QtCore/QtGlobal>

#include <algorithm>
#include <chrono>
#include <thread>

namespace Spark {
namespace {

[[nodiscard]] AccountId ToAccountId(std::uint64_t bare) noexcept {
	return static_cast<AccountId>(bare);
}

} // namespace

GhostModeController &GhostModeController::instance() {
	static GhostModeController controller;
	return controller;
}

void GhostModeController::fire(const QString &event) {
	// Fired on the GUI thread (post-dispatch) so rpl consumers stay on-main.
	_changes.fire_copy(event);
}

rpl::producer<QString> GhostModeController::changes() {
	return _changes.events();
}

GhostModeController::Suppress GhostModeController::shouldSuppressRead(
		const ReadScope &scope,
		MsgId maxId) {
	if (!scope.valid()
		|| !SparkSettings::ghostEnabledFor(
			scope.peerId,
			GhostSubMode::ReadReceipts)) {
		return Suppress::Send;
	}
	// Persist the local watermark so it survives a restart (issue #134), then
	// make the local view match it. The server watermark is untouched here: the
	// account must stay unread for the server for as long as this mode is on.
	Storage::setLocalReadMaxId(
		scope.accountId,
		scope.peerId,
		scope.topicRootId,
		maxId);
	fire(QStringLiteral("read-suppressed:%1:%2")
		.arg(static_cast<qlonglong>(scope.peerId))
		.arg(static_cast<qlonglong>(maxId)));
	return Suppress::Network;
}

void GhostModeController::onReadReceiptAcknowledged(
		const ReadScope &scope,
		MsgId maxId) {
	if (!scope.valid()) {
		return;
	}
	Storage::setServerReadMaxId(
		scope.accountId,
		scope.peerId,
		scope.topicRootId,
		maxId);
}

GhostModeController::Suppress GhostModeController::shouldSuppressStoryRead(
		AccountId accountId,
		PeerId peerId,
		StoryId maxStoryId) {
	if (!accountId
		|| !peerId
		|| !SparkSettings::ghostEnabledFor(peerId, GhostSubMode::Stories)) {
		return Suppress::Send;
	}
	// Persist the local story watermark and mark viewed locally; no MTP request.
	StorageQueue::instance().enqueueStoryRead(
		StoryRead{ accountId, peerId, maxStoryId });
	if (hasHost(accountId)) {
		host(accountId).setStoryViewed(peerId, maxStoryId);
	}
	fire(QStringLiteral("story-read-suppressed:%1:%2")
		.arg(static_cast<qlonglong>(peerId))
		.arg(static_cast<qlonglong>(maxStoryId)));
	return Suppress::Network;
}

GhostModeController::Suppress GhostModeController::shouldSuppressStoryViewIncrement(
		AccountId accountId,
		PeerId peerId,
		StoryId maxStoryId) {
	if (!accountId
		|| !peerId
		|| !SparkSettings::ghostEnabledFor(peerId, GhostSubMode::Stories)) {
		return Suppress::Send;
	}
	if (maxStoryId > 0) {
		StorageQueue::instance().enqueueStoryRead(
			StoryRead{ accountId, peerId, maxStoryId });
		if (hasHost(accountId)) {
			host(accountId).setStoryViewed(peerId, maxStoryId);
		}
	}
	fire(QStringLiteral("story-view-suppressed:%1")
		.arg(static_cast<qlonglong>(peerId)));
	return Suppress::Network;
}

GhostModeController::Suppress GhostModeController::shouldSuppressTyping(
		AccountId accountId,
		PeerId peerId) {
	const auto suppress = peerId
		&& SparkSettings::ghostEnabledFor(peerId, GhostSubMode::TypingActions);
	fire(QStringLiteral("%1:%2:%3")
		.arg(suppress
			? QStringLiteral("typing-suppressed")
			: QStringLiteral("typing-allowed"))
		.arg(static_cast<qlonglong>(accountId))
		.arg(static_cast<qlonglong>(peerId)));
	return suppress ? Suppress::Network : Suppress::Send;
}

GhostModeController::Suppress GhostModeController::shouldSuppressOnlineStatus(
		AccountId accountId) {
	if (!accountId || !SparkSettings::ghostEnabled(GhostSubMode::OnlineStatus)) {
		return Suppress::Send;
	}
	fire(QStringLiteral("online-suppressed:%1")
		.arg(static_cast<qlonglong>(accountId)));
	return Suppress::Network;
}

bool GhostModeController::forceOfflineStatus() {
	return SparkSettings::ghostEnabled(GhostSubMode::OnlineStatus);
}

void GhostModeController::onMessageSent(
		AccountId accountId,
		PeerId peerId) {
	if (!accountId
		|| !hasHost(accountId)
		|| !SparkSettings::ghostEnabled(GhostSubMode::OnlineStatus)) {
		return;
	}
	// Detached-but-managed worker: 250ms after a send, force the account
	// offline again. The UI/MTP dispatch is marshalled back via runOnMain().
	_statusQueue.post([this, accountId, peerId] {
		std::this_thread::sleep_for(std::chrono::milliseconds{ 250 });
		if (!hasHost(accountId)) {
			return;
		}
		host(accountId).runOnMain([this, accountId, peerId] {
			if (!hasHost(accountId)) {
				return;
			}
			// Re-check at dispatch time; the user may have toggled the setting.
			if (SparkSettings::ghostEnabled(GhostSubMode::OnlineStatus)) {
				// MTPaccount_UpdateStatus(MTP_bool(true)) == offline.
				host(accountId).sendAccountUpdateStatus(true);
			}
			fire(QStringLiteral("offline-forced:%1:%2")
				.arg(static_cast<qlonglong>(accountId))
				.arg(static_cast<qlonglong>(peerId)));
		});
	});
}

void GhostModeController::reconcileDialog(
		AccountId accountId,
		PeerId peerId,
		TopicRootId topicRootId,
		MsgId serverReadInboxMaxId) {
	if (!accountId || !peerId) {
		return;
	}
	// Persist the server watermark; flush so the read below sees it.
	Storage::setServerReadMaxId(
		accountId,
		peerId,
		topicRootId,
		serverReadInboxMaxId);

	// Fix for AyuGramDesktop #134: effective = max(server, local).
	const auto localMax = Storage::getLocalReadMaxId(
		accountId,
		peerId,
		topicRootId);
	const auto effective = (std::max)(serverReadInboxMaxId, localMax);

#if defined(SPARK_DESKTOP_BUILD)
	if (localMax > serverReadInboxMaxId && hasHost(accountId)) {
		host(accountId).applyLocalGhostReadTill(
			peerId,
			topicRootId,
			effective);
	}
#else
	if (hasHost(accountId)) {
		host(accountId).applyLocalGhostReadTill(
			peerId,
			topicRootId,
			effective);
	}
#endif
	fire(QStringLiteral("dialog-reconciled:%1")
		.arg(static_cast<qlonglong>(effective)));
}

void GhostModeController::flushRealReads(
		AccountId accountId,
		PeerId peerId,
		TopicRootId topicRootId) {
	if (!accountId
		|| !peerId
		|| !hasHost(accountId)
		|| !SparkSettings::sendReadOnOutgoing()) {
		return;
	}
	StorageQueue::instance().flush();
	const auto localMax = Storage::getLocalReadMaxId(
		accountId,
		peerId,
		topicRootId);
	if (localMax <= 0) {
		return;
	}
	// Manual Ctrl+R / read-on-reply: send the REAL read up to the local
	// watermark. This is an explicit user action, so the ghost gate does not
	// apply; the server watermark moves because the receipt really was sent.
	host(accountId).sendReadHistory(peerId, topicRootId, localMax);
	Storage::setServerReadMaxId(
		accountId,
		peerId,
		topicRootId,
		localMax);
	fire(QStringLiteral("real-reads-flushed:%1")
		.arg(static_cast<qlonglong>(localMax)));
}

void GhostModeController::onOutgoingMessage(
		AccountId accountId,
		PeerId peerId,
		TopicRootId topicRootId,
		MsgId outgoingMsgId) {
	fire(QStringLiteral("outgoing:%1")
		.arg(static_cast<qlonglong>(outgoingMsgId)));
	flushRealReads(accountId, peerId, topicRootId);
}

} // namespace Spark
