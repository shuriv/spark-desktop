// Spark Desktop - Module B: ghost mode controller.
//
// Every suppress* method answers a single question at a real outbound call
// site: may this MTP request be skipped? The call sites are the typed request
// boundaries (Histories::sendReadRequest, Stories::sendMarkAsReadRequest,
// SendProgressManager::send, Updates::updateOnline), so a suppressed packet is
// never built at all. Spark state is persisted only in spark_storage.db and in
// the local read watermark; no MTProto/TL flag is ever repurposed.
#pragma once

#include "spark/spark_async.h"
#include "spark/spark_settings.h"
#include "spark/spark_types.h"

#include <QtCore/QString>

#include <rpl/event_stream.h>
#include <rpl/producer.h>

namespace Spark {

// Identifies the chat a read receipt belongs to. `topicRootId` is
// kNoTopic for a non-forum dialog; the caller resolves the real topic from its
// own model, so this feature stays free of history/data includes.
struct ReadScope {
	AccountId accountId = 0;
	PeerId peerId = 0;
	TopicRootId topicRootId = kNoTopic;

	[[nodiscard]] bool valid() const noexcept {
		return accountId != 0 && peerId != 0;
	}
};

class GhostModeController final {
public:
	enum class Suppress {
		Network,
		Send,
	};

	static GhostModeController &instance();

	// a) Read receipts, called from Histories::sendReadRequest() right before
	//    MTPchannels_ReadHistory / MTPmessages_ReadHistory. On Suppress::Network
	//    the local watermark is persisted, the local read-till mirror is applied
	//    and the displayed unread is derived from that watermark. The server
	//    watermark is deliberately NOT advanced: it may only move when a read
	//    receipt really reached the server.
	[[nodiscard]] Suppress shouldSuppressRead(const ReadScope &scope, MsgId maxId);

	// Called by the same call site for every read receipt that IS sent, so the
	// persisted server watermark stays truthful.
	void onReadReceiptAcknowledged(const ReadScope &scope, MsgId maxId);

	// b) Story reads and typing actions, called from the MTP request sites.
	[[nodiscard]] Suppress shouldSuppressStoryRead(
		AccountId accountId,
		PeerId peerId,
		StoryId maxStoryId);
	// The view counter is a second, independent report of the same watch.
	[[nodiscard]] Suppress shouldSuppressStoryViewIncrement(
		AccountId accountId,
		PeerId peerId,
		StoryId maxStoryId = 0);
	[[nodiscard]] Suppress shouldSuppressTyping(
		AccountId accountId,
		PeerId peerId);

	// c) Online status. shouldSuppressOnlineStatus() is consulted by
	//    Updates::updateOnline() before MTPaccount_UpdateStatus; a suppressed
	//    "going online" report leaves the account offline for the server, which
	//    is the whole point of the mode. onMessageSent() re-asserts the offline
	//    status 250ms after a send through the account's own host adapter.
	//    forceOfflineStatus() is the account-less form of the same question and
	//    is kept for callers that only have the global setting to consult.
	[[nodiscard]] Suppress shouldSuppressOnlineStatus(AccountId accountId);
	[[nodiscard]] bool forceOfflineStatus();
	void onMessageSent(AccountId accountId, PeerId peerId);

	// d) Fix for AyuGramDesktop issue #134: the LOCAL watermark wins over the
	//    server's read_inbox_max_id after a restart.
	void reconcileDialog(
		AccountId accountId,
		PeerId peerId,
		TopicRootId topicRootId,
		MsgId serverReadInboxMaxId);

	// e) Manual Ctrl+R / "read on reply": really send the read history.
	void flushRealReads(
		AccountId accountId,
		PeerId peerId,
		TopicRootId topicRootId);

	// f) Outgoing message hook; forwards to flushRealReads when configured.
	void onOutgoingMessage(
		AccountId accountId,
		PeerId peerId,
		TopicRootId topicRootId,
		MsgId outgoingMsgId);

	// Reactive notification (rpl) for UI consumers; emits a short reason tag.
	[[nodiscard]] rpl::producer<QString> changes();

private:
	GhostModeController() = default;
	GhostModeController(const GhostModeController &) = delete;
	GhostModeController &operator=(const GhostModeController &) = delete;

	void fire(const QString &event);

	// Declared BEFORE the worker so it outlives it: the delayed offline-status
	// task marshals a fire() back to the main thread, and members are destroyed
	// in reverse declaration order.
	rpl::event_stream<QString> _changes;
	AsyncQueue _statusQueue;
};

} // namespace Spark
