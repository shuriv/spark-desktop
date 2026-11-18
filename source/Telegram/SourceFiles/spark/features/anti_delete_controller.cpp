#include "spark/features/anti_delete_controller.h"

#include "spark/spark_host.h"
#include "spark/ai/spark_ai_engine.h"
#include "spark/plugins/spark_plugin_engine.h"
#include "spark/spark_settings.h"
#include "spark/storage/spark_database.h"

#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QString>
#include <QtCore/QVector>

#include <cstdlib>
#include <optional>
#include <utility>
#include <vector>

#if defined(SPARK_DESKTOP_BUILD)
#include "base/unixtime.h"
#include "data/data_document.h"
#include "data/data_document_media.h"
#include "data/data_media_types.h"
#include "data/data_photo.h"
#include "data/data_photo_media.h"
#include "data/data_session.h"
#include "history/history.h"
#include "history/history_item.h"
#include "main/main_session.h"
#include "ui/image/image.h"

#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtGui/QImage>
#else
#include <QtCore/QDateTime>
#endif

namespace Spark {
namespace {

[[nodiscard]] TimeId CurrentUnixTime() {
#if defined(SPARK_DESKTOP_BUILD)
	return static_cast<TimeId>(base::unixtime::now());
#else
	return static_cast<TimeId>(QDateTime::currentSecsSinceEpoch());
#endif
}

// Runtime mirror of TextWithEntities::entities. It is Spark's own JSON blob in
// spark_storage.db, not a TL field: no MTPMessageEntity is written or read.
#if defined(SPARK_DESKTOP_BUILD)
[[nodiscard]] QByteArray SerializeEntities(const TextWithEntities &text) {
	QJsonArray array;
	for (const auto &entity : text.entities) {
		QJsonObject object;
		object.insert(QStringLiteral("type"), static_cast<int>(entity.type()));
		object.insert(QStringLiteral("offset"), entity.offset());
		object.insert(QStringLiteral("length"), entity.length());
		object.insert(QStringLiteral("data"), entity.data());
		array.append(object);
	}
	return QJsonDocument(array).toJson(QJsonDocument::Compact);
}
#endif

} // namespace

#if defined(SPARK_DESKTOP_BUILD)
MessageSnapshot snapshotFromItem(
		const HistoryItem *item,
		bool persistMediaToVault) {
	MessageSnapshot snapshot;
	if (!item) {
		return snapshot;
	}
	const auto accountId = static_cast<AccountId>(
		item->history()->session().userId().bare);
	const auto &text = item->originalText();
	snapshot.accountId = accountId;
	snapshot.peerId = static_cast<PeerId>(item->history()->peer->id.value);
	snapshot.topicRootId = static_cast<TopicRootId>(item->topicRootId().bare);
	snapshot.msgId = static_cast<MsgId>(item->id.bare);
	snapshot.senderId = static_cast<SenderId>(item->from()->id.value);
	snapshot.date = static_cast<TimeId>(item->date());
	snapshot.replyToMsgId = static_cast<MsgId>(item->replyToId().bare);
	// ttlDestroyAt() is the absolute destruction moment. The archive stores a
	// period, so only a positive difference is one: 0 means "no timer" and an
	// already-elapsed deadline must not become a negative period.
	const auto destroyAt = static_cast<TimeId>(item->ttlDestroyAt());
	snapshot.ttlPeriod = (destroyAt > snapshot.date)
		? (destroyAt - snapshot.date)
		: TimeId{ 0 };
	snapshot.textPlain = text.text;
	snapshot.entitiesJson = SerializeEntities(text);
	if (const auto *media = item->media()) {
		const bool canPersist = persistMediaToVault
			&& !SparkSettings::streamerMode()
			&& snapshot.accountId != 0
			&& snapshot.peerId != 0
			&& snapshot.msgId > 0;
		if (auto *photo = media->photo()) {
			if (canPersist) {
				const auto vaultPath = SparkSettings::mediaVaultDir()
					+ u"/deleted_%1_%2_%3.jpg"_q
						.arg(snapshot.accountId)
						.arg(snapshot.peerId)
						.arg(snapshot.msgId);
				bool saved = QFileInfo::exists(vaultPath)
					&& (QFileInfo(vaultPath).size() > 0);
				int photoW = photo->width();
				int photoH = photo->height();
				if (!saved) {
					auto photoView = photo->activeMediaView();
					if (!photoView) {
						photoView = photo->createMediaView();
					}
					if (photoView) {
						auto bytes = photoView->imageBytes(
							Data::PhotoSize::Large);
						auto *img = photoView->image(
							Data::PhotoSize::Large);
						if (bytes.isEmpty() && (!img || img->isNull())) {
							bytes = photoView->imageBytes(
								Data::PhotoSize::Thumbnail);
							img = photoView->image(
								Data::PhotoSize::Thumbnail);
						}
						if (img && !img->isNull()) {
							if (photoW <= 0) {
								photoW = img->width();
							}
							if (photoH <= 0) {
								photoH = img->height();
							}
						}
						if (!bytes.isEmpty()) {
							if (photoW <= 0 || photoH <= 0) {
								const auto decoded = QImage::fromData(bytes);
								if (!decoded.isNull()) {
									photoW = decoded.width();
									photoH = decoded.height();
								}
							}
							QFile file(vaultPath);
							if (file.open(QIODevice::WriteOnly)) {
								saved = (file.write(bytes) == bytes.size());
							}
						} else if (img && !img->isNull()) {
							saved = img->original().save(vaultPath, "JPG");
						}
					}
				}
				if (saved) {
					snapshot.mediaPath = vaultPath;
					QJsonObject meta;
					meta.insert(u"kind"_q, u"photo"_q);
					meta.insert(u"w"_q, photoW);
					meta.insert(u"h"_q, photoH);
					snapshot.mediaMetaJson = QJsonDocument(meta).toJson(
						QJsonDocument::Compact);
				}
			}
		} else if (auto *doc = media->document()) {
			snapshot.mediaPath = doc->filepath(true);
			QString kind = u"file"_q;
			if (doc->isVoiceMessage()) {
				kind = u"voice"_q;
			} else if (doc->isVideoMessage()) {
				kind = u"round"_q;
			} else if (doc->sticker()) {
				kind = u"sticker"_q;
			} else if (doc->isAnimation()) {
				kind = u"gif"_q;
			} else if (doc->isVideoFile()) {
				kind = u"video"_q;
			} else if (doc->isAudioFile() || doc->isSong()) {
				kind = u"audio"_q;
			}

			QString stickerAlt;
			QString stickerType;
			if (const auto *st = doc->sticker()) {
				stickerAlt = st->alt;
				stickerType = st->isLottie()
					? u"tgs"_q
					: (st->isWebm() ? u"webm"_q : u"webp"_q);
			}

			if (persistMediaToVault) {
				QJsonObject meta;
				meta.insert(u"kind"_q, kind);
				meta.insert(u"mime"_q, doc->mimeString());
				meta.insert(u"filename"_q, doc->filename());
				meta.insert(u"w"_q, doc->dimensions.width());
				meta.insert(u"h"_q, doc->dimensions.height());
				meta.insert(
					u"durationMs"_q,
					doc->hasDuration()
						? static_cast<qint64>(doc->duration())
						: qint64(-1));
				if (const auto *v = doc->voice(); v && !v->waveform.isEmpty()) {
					const QByteArray rawWave(
						reinterpret_cast<const char*>(v->waveform.constData()),
						v->waveform.size());
					meta.insert(
						u"waveform"_q,
						QString::fromLatin1(rawWave.toBase64()));
				}
				if (!stickerAlt.isEmpty() || !stickerType.isEmpty()) {
					meta.insert(u"stickerAlt"_q, stickerAlt);
					meta.insert(u"stickerType"_q, stickerType);
				}
				if (const auto *song = doc->song()) {
					if (!song->title.isEmpty()) {
						meta.insert(u"songTitle"_q, song->title);
					}
					if (!song->performer.isEmpty()) {
						meta.insert(u"songPerformer"_q, song->performer);
					}
				}
				snapshot.mediaMetaJson = QJsonDocument(meta).toJson(
					QJsonDocument::Compact);
			}

			if (canPersist) {
				auto safeName = QFileInfo(doc->filename()).fileName();
				safeName.replace(QChar('/'), QChar('_'));
				safeName.replace(QChar('\\'), QChar('_'));
				safeName.replace(QChar(':'), QChar('_'));
				if (safeName.isEmpty()) {
					if (kind == u"voice"_q) {
						safeName = u"voice.ogg"_q;
					} else if (kind == u"round"_q) {
						safeName = u"round.mp4"_q;
					} else if (kind == u"sticker"_q) {
						safeName = (stickerType == u"tgs"_q)
							? u"sticker.tgs"_q
							: (stickerType == u"webm"_q
								? u"sticker.webm"_q
								: u"sticker.webp"_q);
					} else if (kind == u"gif"_q) {
						safeName = u"anim.mp4"_q;
					} else if (kind == u"video"_q) {
						safeName = u"video.mp4"_q;
					} else if (kind == u"audio"_q) {
						safeName = u"audio.mp3"_q;
					} else {
						safeName = u"file.bin"_q;
					}
				}
				const auto vaultPath = SparkSettings::mediaVaultDir()
					+ u"/deleted_%1_%2_%3_%4"_q
						.arg(snapshot.accountId)
						.arg(snapshot.peerId)
						.arg(snapshot.msgId)
						.arg(safeName);
				if (QFileInfo::exists(vaultPath)
					&& QFileInfo(vaultPath).size() > 0) {
					snapshot.mediaPath = vaultPath;
				} else if (!snapshot.mediaPath.isEmpty()
					&& QFileInfo::exists(snapshot.mediaPath)) {
					if (QFile::copy(snapshot.mediaPath, vaultPath)) {
						snapshot.mediaPath = vaultPath;
					}
				} else {
					auto docView = doc->activeMediaView();
					if (!docView) {
						docView = doc->createMediaView();
					}
					const auto bytes = docView
						? docView->bytes()
						: QByteArray();
					if (!bytes.isEmpty()) {
						QFile file(vaultPath);
						if (file.open(QIODevice::WriteOnly)
							&& (file.write(bytes) == bytes.size())) {
							snapshot.mediaPath = vaultPath;
						}
					}
				}
			}
		}
		if (snapshot.textPlain.isEmpty()) {
			if (media->photo()) {
				snapshot.textPlain = u"[Photo]"_q;
			} else if (const auto *doc = media->document()) {
				if (doc->isVoiceMessage()) {
					snapshot.textPlain = u"[Voice message]"_q;
				} else if (doc->isVideoMessage()) {
					snapshot.textPlain = u"[Video message]"_q;
				} else if (doc->sticker()) {
					snapshot.textPlain = u"[Sticker]"_q;
				} else if (doc->isAnimation()) {
					snapshot.textPlain = u"[GIF]"_q;
				} else if (doc->isVideoFile()) {
					snapshot.textPlain = u"[Video]"_q;
				} else if (doc->isAudioFile() || doc->isSong()) {
					snapshot.textPlain = u"[Audio]"_q;
				} else {
					const auto name = doc->filename();
					snapshot.textPlain = name.isEmpty()
						? u"[File]"_q
						: (u"[File: "_q + name + u"]"_q);
				}
			} else if (media->poll()) {
				snapshot.textPlain = u"[Poll]"_q;
			} else if (media->sharedContact()) {
				snapshot.textPlain = u"[Contact]"_q;
			} else if (media->location()) {
				snapshot.textPlain = u"[Location]"_q;
			} else if (media->call()) {
				snapshot.textPlain = u"[Call]"_q;
			} else {
				snapshot.textPlain = u"[Media]"_q;
			}
		}
	}
	return snapshot;
}

MessageSnapshot AntiDeleteController::snapshotFromItem(
		const HistoryItem *item,
		bool persistMediaToVault) {
	return Spark::snapshotFromItem(item, persistMediaToVault);
}
#endif

AntiDeleteController &AntiDeleteController::instance() {
	static AntiDeleteController controller;
	return controller;
}

bool AntiDeleteController::isTtlExpiration(
		const MessageSnapshot &snapshot,
		TimeId now) {
	if (snapshot.ttlPeriod <= 0) {
		return false;
	}
	const TimeId expiresAt = snapshot.date + snapshot.ttlPeriod;
	const auto delta = static_cast<long long>(now)
		- static_cast<long long>(expiresAt);
	// std::abs(long long) is provided by <cstdlib>.
	return std::abs(delta) <= 15;
}

void AntiDeleteController::onMessagesReceived(
		const QVector<MessageSnapshot> &snapshots) {
	if (SparkSettings::streamerMode() || !StorageQueue::instance().acceptsWork()) {
		return;
	}
	auto &cache = MemorySnapshotCache::instance();
	for (const auto &snapshot : snapshots) {
		if (snapshot.valid()) {
			cache.put(snapshot); // RAM only: zero SQLite writes
		}
	}
}

void AntiDeleteController::onItemReceived(HistoryItem *item) {
#if defined(SPARK_DESKTOP_BUILD)
	if (!StorageQueue::instance().acceptsWork()) {
		return;
	}
	const auto snapshot = snapshotFromItem(item);
	if (snapshot.valid() && IsServerMsgId(item->id)
		&& !SparkSettings::streamerMode()) {
		MemorySnapshotCache::instance().put(snapshot);
		Ai::Engine::instance().indexIncoming(snapshot);
		Plugins::PythonEngine::instance().notifyMessage(snapshot);
	}
#else
	Q_UNUSED(item);
#endif
}

void AntiDeleteController::handleDeletion(
		AccountId accountId,
		PeerId peerId,
		const QVector<MsgId> &ids,
		bool channel,
		bool self) {
	// Honor the "save my own deletions" setting for local deletions.
	if (self && !SparkSettings::saveSelfDeleted()) {
		return;
	}

	const TimeId now = CurrentUnixTime();
	auto &cache = MemorySnapshotCache::instance();
	auto &queue = StorageQueue::instance();
	auto &adapter = host(accountId);

	for (const MsgId msgId : ids) {
		// Resolve the snapshot from the live item first, then the L1 cache.
		std::optional<MessageSnapshot> resolved =
			adapter.liveSnapshot(peerId, msgId);
		if (!resolved) {
			resolved = cache.take(accountId, peerId, msgId);
		} else {
			// Keep the L1 cache consistent (erase() is intentionally void).
			cache.erase(accountId, peerId, msgId);
		}
		if (!resolved || !resolved->valid()) {
			continue;
		}

		MessageSnapshot snapshot = std::move(*resolved);
		snapshot.accountId = accountId;
		snapshot.peerId = peerId;
		snapshot.msgId = msgId;

		const bool ttlExpired = isTtlExpiration(snapshot, now);
		if (ttlExpired && !SparkSettings::saveTtlExpiredMessages()) {
			// A.1.4: routine TTL expiration - skip badge + archive entirely.
			continue;
		}

		DeletedRecord record;
		record.snapshot = std::move(snapshot);
		record.deletedAt = now;
		record.isTtlExpired = ttlExpired;

		// Mark the live item deleted + repaint, then enqueue ONLY the deleted
		// record. The FTS/vector/message-index paths are untouched here.
		const bool marked = adapter.markItemDeleted(
			peerId, msgId, true, now);
		adapter.requestItemRepaint(peerId, msgId);
		queue.enqueueDeleted(std::move(record));

		if (!marked) {
			// The item was already gone; the archived record still drives
			// rehydration via injectDeletedItem(). channel/self describe the
			// deletion kind for the diagnostic toast.
			const auto kind = self
				? QStringLiteral("self-deleted")
				: (channel
					? QStringLiteral("channel-deleted")
					: QStringLiteral("deleted"));
			adapter.showToast(
				QStringLiteral("Spark: archived a %1 message").arg(kind));
		}
	}
}

void AntiDeleteController::onRemoteDeletion(
		AccountId accountId,
		PeerId peerId,
		const QVector<MsgId> &ids,
		bool channel) {
	handleDeletion(accountId, peerId, ids, channel, false);
}

void AntiDeleteController::onSelfDeletion(
		AccountId accountId,
		PeerId peerId,
		const QVector<MsgId> &ids,
		bool channel) {
	handleDeletion(accountId, peerId, ids, channel, true);
}

void AntiDeleteController::onItemsDeletion(
		AccountId accountId,
		const QVector<HistoryItem*> &items,
		bool channel,
		bool self) {
#if defined(SPARK_DESKTOP_BUILD)
	if (self && !SparkSettings::saveSelfDeleted()) {
		return;
	}
	const TimeId now = CurrentUnixTime();
	auto &cache = MemorySnapshotCache::instance();
	auto &queue = StorageQueue::instance();

	for (const auto *item : items) {
		const auto snapshot = snapshotFromItem(item, true);
		if (!snapshot.valid()) {
			continue;
		}
		// The item knows its own peer, so a deletion is archived under the real
		// chat even when the caller only has message ids.
		const auto peerId = snapshot.peerId;
		const auto msgId = snapshot.msgId;
		// Keep the L1 cache from re-archiving the same message later: the
		// deletion record below is the authority from now on.
		cache.erase(accountId, peerId, msgId);

		const bool ttlExpired = isTtlExpiration(snapshot, now);
		if (ttlExpired && !SparkSettings::saveTtlExpiredMessages()) {
			continue;
		}

		DeletedRecord record;
		record.snapshot = snapshot;
		record.deletedAt = now;
		record.isTtlExpired = ttlExpired;
		queue.enqueueDeleted(std::move(record));
	}
	Q_UNUSED(channel);
#else
	Q_UNUSED(accountId);
	Q_UNUSED(items);
	Q_UNUSED(channel);
	Q_UNUSED(self);
#endif
}

void AntiDeleteController::snapshotForDeletion(
		AccountId accountId,
		const QVector<MsgId> &ids,
		const ItemResolver &resolve) {
#if defined(SPARK_DESKTOP_BUILD)
	if (!resolve) {
		return;
	}
	const TimeId now = CurrentUnixTime();
	auto &cache = MemorySnapshotCache::instance();
	auto &queue = StorageQueue::instance();

	for (const MsgId msgId : ids) {
		const auto snapshot = snapshotFromItem(resolve(msgId), true);
		if (!snapshot.valid()) {
			continue;
		}
		const auto peerId = snapshot.peerId;
		cache.erase(accountId, peerId, msgId);

		const bool ttlExpired = isTtlExpiration(snapshot, now);
		if (ttlExpired && !SparkSettings::saveTtlExpiredMessages()) {
			continue;
		}

		DeletedRecord record;
		record.snapshot = snapshot;
		record.deletedAt = now;
		record.isTtlExpired = ttlExpired;
		queue.enqueueDeleted(std::move(record));
	}
#else
	Q_UNUSED(accountId);
	Q_UNUSED(ids);
	Q_UNUSED(resolve);
#endif
}

void AntiDeleteController::onEditedMessage(HistoryItem *item, TimeId editDate) {
#if defined(SPARK_DESKTOP_BUILD)
	// Only a real incoming edit carries an edit date: the local echo path that
	// calls applyEdition() without one must not be archived as an edit.
	if (!item || editDate <= 0) {
		return;
	}
	const auto original = snapshotFromItem(item);
	if (!original.valid()) {
		return;
	}
	onMessageEdit(
		original.accountId,
		original.peerId,
		original.msgId,
		original.textPlain,
		original.entitiesJson,
		original.mediaPath,
		editDate);
#else
	Q_UNUSED(item);
	Q_UNUSED(editDate);
#endif
}

void AntiDeleteController::onMessageEdit(
		AccountId accountId,
		PeerId peerId,
		MsgId msgId,
		const QString &oldText,
		const QByteArray &oldEntitiesJson,
		const QString &oldMediaPath,
		TimeId editDate) {
	// The caller captured the ORIGINAL TextWithEntities before upstream applied
	// the edit; oldText/oldEntitiesJson/oldMediaPath are that pre-mutation
	// snapshot. Only the revision is persisted (single coalesced write).
	EditedRevision revision;
	revision.accountId = accountId;
	revision.peerId = peerId;
	revision.msgId = msgId;
	revision.editDate = editDate;
	revision.oldText = oldText;
	revision.oldEntitiesJson = oldEntitiesJson;
	revision.oldMediaPath = oldMediaPath;
	if (revision.valid()) {
		StorageQueue::instance().enqueueRevision(std::move(revision));
	}
}

void AntiDeleteController::rehydrateHistorySlice(
		AccountId accountId,
		PeerId peerId,
		MessageIdRange range) {
	if (!accountId
		|| !peerId
		|| (range.maxId < range.minId)
		|| SparkSettings::streamerMode()) {
		return;
	}
	_rehydrateQueue.post([accountId, peerId, range] {
		if (SparkSettings::streamerMode()) {
			return;
		}
		StorageQueue::instance().flush();
		auto records = Storage::deletedInPeerRange(accountId, peerId, range);
		if (records.empty()) {
			return;
		}
		host(accountId).runOnMain(
			[accountId, peerId, records = std::move(records)] {
				if (SparkSettings::streamerMode()) {
					return;
				}
				auto &adapter = host(accountId);
				for (const auto &record : records) {
					const bool injected = adapter.injectDeletedItem(
						peerId,
						record.snapshot.topicRootId,
						record);
					if (injected) {
						adapter.requestItemRepaint(
							peerId,
							record.snapshot.msgId);
					}
				}
			});
	});
}

void AntiDeleteController::rehydrateForumTopicSlice(
		AccountId accountId,
		PeerId peerId,
		TopicRootId topicRootId,
		MessageIdRange range) {
	if (!accountId
		|| !peerId
		|| (range.maxId < range.minId)
		|| SparkSettings::streamerMode()) {
		return;
	}
	// Post the whole flush + query to the controller's dedicated executor so
	// no SQLite statement ever runs on crl::on_main.
	_rehydrateQueue.post([accountId, peerId, topicRootId, range] {
		if (SparkSettings::streamerMode()) {
			return;
		}
		StorageQueue::instance().flush();
		auto records = Storage::deletedInRange(
			accountId, peerId, topicRootId, range);
		if (records.empty()) {
			return;
		}
		host(accountId).runOnMain(
			[accountId, peerId, topicRootId, records = std::move(records)] {
				if (SparkSettings::streamerMode()) {
					return;
				}
				auto &adapter = host(accountId);
				for (const auto &record : records) {
					const bool injected = adapter.injectDeletedItem(
						peerId, topicRootId, record);
					if (injected) {
						adapter.requestItemRepaint(
							peerId, record.snapshot.msgId);
					}
				}
			});
	});
}

void AntiDeleteController::purgeAll() {
	// Streamer / panic hotkey: drop every in-memory artifact and badge.
	MemorySnapshotCache::instance().clear();
	host().clearDeletedBadges();
}

} // namespace Spark
