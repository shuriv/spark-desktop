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
#include "data/data_session.h"
#include "history/history.h"
#include "history/history_item.h"
#include "main/main_session.h"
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
MessageSnapshot snapshotFromItem(const HistoryItem *item) {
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
	return snapshot;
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
		const auto snapshot = snapshotFromItem(item);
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
		const auto snapshot = snapshotFromItem(resolve(msgId));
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

void AntiDeleteController::rehydrateForumTopicSlice(
		AccountId accountId,
		PeerId peerId,
		TopicRootId topicRootId,
		MessageIdRange range) {
	// Post the whole flush + query to the controller's dedicated executor so
	// no SQLite statement ever runs on crl::on_main.
	_rehydrateQueue.post([accountId, peerId, topicRootId, range] {
		StorageQueue::instance().flush();
		const std::vector<DeletedRecord> records = Storage::deletedInRange(
			accountId, peerId, topicRootId, range);
		if (records.empty()) {
			return;
		}
		for (const auto &record : records) {
			// Marshal every UI mutation back through the host adapter.
			host(accountId).runOnMain([accountId, peerId, topicRootId, record] {
				const bool injected = host(accountId).injectDeletedItem(
					peerId, topicRootId, record);
				if (injected) {
					host(accountId).requestItemRepaint(
						peerId, record.snapshot.msgId);
				}
			});
		}
	});
}

void AntiDeleteController::purgeAll() {
	// Streamer / panic hotkey: drop every in-memory artifact and badge.
	MemorySnapshotCache::instance().clear();
	host().clearDeletedBadges();
}

} // namespace Spark
