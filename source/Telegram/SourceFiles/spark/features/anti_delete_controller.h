// Spark Desktop - Module A: anti-delete controller.
//
// Receiving a message performs ZERO SQLite writes: snapshots land in the L1
// MemorySnapshotCache only. A deletion event promotes exactly one record to
// the coalesced StorageQueue. Routine TTL expirations (spec A.1.4) are skipped
// unless the user opted into saving them.
#pragma once

#include "spark/spark_async.h"
#include "spark/spark_types.h"

#include <QtCore/QByteArray>
#include <QtCore/QString>
#include <QtCore/QVector>

#include <optional>
#include <utility>

class HistoryItem;

namespace Spark {

#if defined(SPARK_DESKTOP_BUILD)
// The single snapshot projector used by every upstream hook, so the RAM cache,
// the deletion archive and the revision archive all see the same fields from
// the same accessors. An item that is gone yields an invalid snapshot.
[[nodiscard]] MessageSnapshot snapshotFromItem(
	const HistoryItem *item,
	bool persistMediaToVault = false);
#endif

class AntiDeleteController final {
public:
	static AntiDeleteController &instance();

#if defined(SPARK_DESKTOP_BUILD)
	[[nodiscard]] static MessageSnapshot snapshotFromItem(
		const HistoryItem *item,
		bool persistMediaToVault = false);
#endif

	// a) Copy into MemorySnapshotCache::put() ONLY. No StorageQueue call.
	void onMessagesReceived(const QVector<MessageSnapshot> &snapshots);

	// a') Same as (a) for already-materialized items. Called once per item by
	//     Data::Session::addNewMessage(), so sender, entities, reply, topic and
	//     media come from the live item after its components are applied
	//     instead of from a partially populated TL payload.
	void onItemReceived(HistoryItem *item);

	// b) Remote / self deletions. Resolves the snapshot from
	//    host().liveSnapshot() first, then MemorySnapshotCache::take().
	void onRemoteDeletion(
		AccountId accountId,
		PeerId peerId,
		const QVector<MsgId> &ids,
		bool channel);
	void onSelfDeletion(
		AccountId accountId,
		PeerId peerId,
		const QVector<MsgId> &ids,
		bool channel);

	// b') Deletion of items that are still alive at the call site. Must be
	//     called BEFORE upstream destroys them; the real peer comes from the
	//     item itself, never from a placeholder id.
	void onItemsDeletion(
		AccountId accountId,
		const QVector<HistoryItem*> &items,
		bool channel,
		bool self);

	// b'') Deletion update that carries message ids only (the non-channel
	//      updateDeleteMessages shape). The hook resolves each id through the
	//      live-item index and projects it with snapshotFromItem(), so the
	//      record lands under the real peer instead of a placeholder.
	using ItemResolver = Fn<HistoryItem *(MsgId)>;
	void snapshotForDeletion(
		AccountId accountId,
		const QVector<MsgId> &ids,
		const ItemResolver &resolve);

	// c) A real incoming edit, applied at Data::Session::updateEditedMessage.
	//    The pre-mutation text is read from the live item inside the call, so
	//    the caller cannot pass an already-mutated snapshot.
	void onEditedMessage(HistoryItem *item, TimeId editDate);

	// c') Explicit pre-mutation form, kept for callers that already hold the
	//     original text and entities. Enqueues a single EditedRevision.
	void onMessageEdit(
		AccountId accountId,
		PeerId peerId,
		MsgId msgId,
		const QString &oldText,
		const QByteArray &oldEntitiesJson,
		const QString &oldMediaPath,
		TimeId editDate);

	// d) History & forum-topic slice rehydration. Flushes StorageQueue, runs
	//    Storage queries off the GUI thread on _rehydrateQueue, and marshals
	//    each injectDeletedItem() back via host(accountId).runOnMain().
	void rehydrateHistorySlice(
		AccountId accountId,
		PeerId peerId,
		MessageIdRange range);
	void rehydrateForumTopicSlice(
		AccountId accountId,
		PeerId peerId,
		TopicRootId topicRootId,
		MessageIdRange range);

	// e) Streamer / panic hotkey: wipe every in-memory artifact and badge.
	void purgeAll();

	// Spec A.1.4: a TTL expiry is "routine" when a positive ttlPeriod exists
	// and the deletion lands within 15s of (date + ttlPeriod). Public static
	// and free of tdesktop dependencies so it is unit-testable.
	[[nodiscard]] static bool isTtlExpiration(
		const MessageSnapshot &snapshot,
		TimeId now);

private:
	AntiDeleteController() = default;
	AntiDeleteController(const AntiDeleteController &) = delete;
	AntiDeleteController &operator=(const AntiDeleteController &) = delete;

	void handleDeletion(
		AccountId accountId,
		PeerId peerId,
		const QVector<MsgId> &ids,
		bool channel,
		bool self);

	// Dedicated strictly-serial executor: the SQLite query never runs on
	// crl::on_main. Joined automatically when the singleton is destroyed.
	AsyncQueue _rehydrateQueue;
};

} // namespace Spark
