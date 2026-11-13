// Spark Desktop - host adapter.
//
// Spark subsystems never include data_session.h / apiwrap.h / history_item.h.
// The upstream patch files under spark/patches/ implement this interface in
// terms of Main::Session, Data::Session, HistoryItem and HistoryView::Element.
// This keeps Module A-E testable without a full tdesktop build and gives the
// build a single, explicit seam between upstream and Spark code.
#pragma once

#include "spark/spark_async.h"
#include "spark/spark_types.h"

#include <QtCore/QString>
#include <QtCore/QVector>

#include <optional>
#include <vector>

class QWidget;

namespace Spark {

class HostAdapter {
public:
	virtual ~HostAdapter() = default;

	// ---- Identity / navigation -------------------------------------------
	// The owning account of this adapter. Spark's AccountId is the tdesktop
	// session user id, so every adapter answers for exactly one account.
	[[nodiscard]] virtual AccountId activeAccountId() const = 0;
	[[nodiscard]] virtual PeerId activePeerId() const = 0;
	[[nodiscard]] virtual TopicRootId activeTopicRootId() const = 0;
	virtual void runOnMain(Task task) = 0;
	[[nodiscard]] virtual QWidget *mainWindow() = 0;
	virtual void showToast(const QString &text) = 0;
	virtual void openMessage(PeerId peerId, MsgId msgId) = 0;

	// ---- Module A: live item lookup, deletion marking, rehydration --------
	[[nodiscard]] virtual std::optional<MessageSnapshot> liveSnapshot(
		PeerId peerId,
		MsgId msgId) const = 0;
	virtual bool markItemDeleted(
		PeerId peerId,
		MsgId msgId,
		bool deleted,
		TimeId deletedAt) = 0;
	virtual void requestItemRepaint(PeerId peerId, MsgId msgId) = 0;
	[[nodiscard]] virtual bool injectDeletedItem(
		PeerId peerId,
		TopicRootId topicRootId,
		const DeletedRecord &record) = 0;
	virtual void showRevisionsBox(PeerId peerId, MsgId msgId) = 0;
	virtual void clearDeletedBadges() = 0;
	[[nodiscard]] virtual QVector<MessageSnapshot> unreadSnapshots(
		PeerId peerId,
		TopicRootId topicRootId,
		int limit) const = 0;

	// ---- Module B: ghost mode ---------------------------------------------
	[[nodiscard]] virtual MsgId serverReadInboxMaxId(
		PeerId peerId,
		TopicRootId topicRootId) const = 0;
	[[nodiscard]] virtual int countMessagesAbove(
		PeerId peerId,
		TopicRootId topicRootId,
		MsgId maxId) const = 0;
	virtual void applyLocalGhostReadTill(
		PeerId peerId,
		TopicRootId topicRootId,
		MsgId maxId) = 0;
	virtual void setUnreadCount(
		PeerId peerId,
		TopicRootId topicRootId,
		int count) = 0;
	// Sends the real MTPmessages_ReadHistory / MTPchannels_ReadHistory.
	virtual void sendReadHistory(
		PeerId peerId,
		TopicRootId topicRootId,
		MsgId maxId) = 0;
	virtual void sendAccountUpdateStatus(bool offline) = 0;
	virtual void setStoryViewed(PeerId peerId, StoryId maxStoryId) = 0;

	// ---- Module D/E: AI streaming and UI ----------------------------------
	virtual void pushTranslationToken(const QString &token) = 0;
	virtual void finishTranslation() = 0;
	virtual void setTranslationBarVisible(bool visible) = 0;
	virtual void setComposerText(const QString &text) = 0;
	[[nodiscard]] virtual QString composerText() const = 0;
	virtual void blurSensitiveChats(bool blurred) = 0;
	virtual void setSparkMenusVisible(bool visible) = 0;
	virtual void setStreamerOverlaysVisible(bool visible) = 0;
};

// Safe default so host() never dereferences null during standalone tests.
class NullHostAdapter final : public HostAdapter {
public:
	[[nodiscard]] AccountId activeAccountId() const override;
	[[nodiscard]] PeerId activePeerId() const override;
	[[nodiscard]] TopicRootId activeTopicRootId() const override;
	void runOnMain(Task task) override;
	[[nodiscard]] QWidget *mainWindow() override;
	void showToast(const QString &text) override;
	void openMessage(PeerId peerId, MsgId msgId) override;
	[[nodiscard]] std::optional<MessageSnapshot> liveSnapshot(
		PeerId peerId, MsgId msgId) const override;
	bool markItemDeleted(
		PeerId peerId, MsgId msgId, bool deleted, TimeId deletedAt) override;
	void requestItemRepaint(PeerId peerId, MsgId msgId) override;
	[[nodiscard]] bool injectDeletedItem(
		PeerId peerId,
		TopicRootId topicRootId,
		const DeletedRecord &record) override;
	void showRevisionsBox(PeerId peerId, MsgId msgId) override;
	void clearDeletedBadges() override;
	[[nodiscard]] QVector<MessageSnapshot> unreadSnapshots(
		PeerId peerId, TopicRootId topicRootId, int limit) const override;
	[[nodiscard]] MsgId serverReadInboxMaxId(
		PeerId peerId, TopicRootId topicRootId) const override;
	[[nodiscard]] int countMessagesAbove(
		PeerId peerId, TopicRootId topicRootId, MsgId maxId) const override;
	void applyLocalGhostReadTill(
		PeerId peerId, TopicRootId topicRootId, MsgId maxId) override;
	void setUnreadCount(
		PeerId peerId, TopicRootId topicRootId, int count) override;
	void sendReadHistory(
		PeerId peerId, TopicRootId topicRootId, MsgId maxId) override;
	void sendAccountUpdateStatus(bool offline) override;
	void setStoryViewed(PeerId peerId, StoryId maxStoryId) override;
	void pushTranslationToken(const QString &token) override;
	void finishTranslation() override;
	void setTranslationBarVisible(bool visible) override;
	void setComposerText(const QString &text) override;
	[[nodiscard]] QString composerText() const override;
	void blurSensitiveChats(bool blurred) override;
	void setSparkMenusVisible(bool visible) override;
	void setStreamerOverlaysVisible(bool visible) override;
};

// ---------------------------------------------------------------------------
// Host registry.
//
// Two distinct lookups exist on purpose:
//
//   * host() is the active UI adapter: the window the user is working in. It
//     answers with the standalone registration installed by
//     installHostAdapter(), or with an inert NullHostAdapter when nothing is
//     registered.
//
//   * host(accountId) is the account-isolated lookup the privacy worker needs.
//     It answers with that account's own adapter through the installed
//     resolver, or with NullHostAdapter. It NEVER substitutes the active or
//     global account, because doing so would run a privacy action against the
//     wrong account.
//
// The installer owns every adapter it registers and must drop it on the
// account lifetime edge. Post-logout the resolver stops answering for that
// account, so a later lookup can no longer reach a dead session.
//
// host() and host(AccountId) are guaranteed non-null, so no caller needs a
// null check. Both may be called from any thread; the adapter itself decides
// how to reach the GUI thread.
// ---------------------------------------------------------------------------
using HostResolver = HostAdapter *(*)(AccountId accountId);

void installHostResolver(HostResolver resolver);
void clearHostResolver();
void installHostAdapter(HostAdapter *adapter);
[[nodiscard]] HostAdapter &host();
[[nodiscard]] HostAdapter &host(AccountId accountId);
[[nodiscard]] bool hasHost();
[[nodiscard]] bool hasHost(AccountId accountId);

} // namespace Spark
