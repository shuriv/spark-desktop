// Spark Desktop - concrete HostAdapter for the tdesktop fork.
//
// The class has exactly one definition so both build shapes share the same
// override table:
//   * SPARK_DESKTOP_BUILD: the method bodies talk to Main::Session,
//     Data::Session, HistoryItem, Data::ForumTopic, Data::Stories, ApiWrap and
//     HistoryView::Element. runOnMain() marshals through crl::on_main.
//   * standalone (#else): no tdesktop header is referenced at all. Runtime
//     state lives in the in-memory maps below and every UI action is a no-op,
//     which makes this translation unit buildable in this repository.
//
// Spark never repurposes an MTProto/TL flag. Everything Spark-specific is
// either a runtime field mirrored on HistoryItem by the upstream hooks in
// spark/patches/ or a row in spark_storage.db.
#pragma once

#include "spark/spark_host.h"
#include "spark/spark_types.h"

#include <QtCore/QPointer>
#include <QtCore/QString>
#include <QtCore/QVector>

#include <mutex>
#include <optional>
#include <unordered_map>

// base::weak_ptr is what makes the session binding lifetime-safe: Main::Session
// derives from base::has_weak_ptr and is not a QObject, so QPointer cannot be
// used for it.
#include <base/weak_ptr.h>

#include <rpl/variable.h>

class QWidget;
namespace Ui { class InputField; }

namespace Main {
class Session;
} // namespace Main

class HistoryWidget;

namespace Window {
class SessionController;
class HistoryHider;
} // namespace Window

namespace Spark {

class DesktopHostAdapter final : public HostAdapter {
public:
	DesktopHostAdapter();
	~DesktopHostAdapter() override;

	// ---- Lifecycle --------------------------------------------------------
	// Bind this adapter to one account session and register it as that
	// account's host. The session is held weakly, so a logout invalidates it
	// without leaving a stale pointer behind.
	void bindSession(Main::Session *session);
	// Drop every external binding. The adapter stays allocated and safe: all
	// operations become no-ops, which is what host() hands out after logout.
	void detach();
	// The window this adapter speaks for. Held weakly: window switch, window
	// close and application shutdown clear it automatically.
	void setController(Window::SessionController *controller);
	void setMainWindow(QWidget *widget);
	// The chat screen that shows this account's composer. Held weakly, so a
	// closed or switched chat screen clears it automatically and the composer
	// binding can never outlive the widget it writes to.
	void setComposer(HistoryWidget *composer);
	void removeComposer(HistoryWidget *composer);
	[[nodiscard]] bool ownsWindow(QWidget *window) const;
	void addWindow(Window::SessionController *controller);
	void removeWindow(Window::SessionController *controller);
	void addInputField(::Ui::InputField *field, std::function<void(QString)> apply);
	void removeInputField(::Ui::InputField *field);
	void syncPrivacyWindows();
	// Pushed by the chat section screen whenever the open chat or forum topic
	// changes; this is the adapter's answer for activePeerId() and
	// activeTopicRootId().
	void setActiveAccountId(AccountId accountId);
	void setActiveChat(PeerId peerId, TopicRootId topicRootId);
	// Ask the bound window controller which chat is open. Used right after
	// binding, so the adapter is never stuck with a stale peer until the chat
	// screen pushes a change.
	void refreshActiveChatFromController();
	// Upstream processMessages() mirrors every live item here so the adapter
	// can always resolve a snapshot without rebuilding it from a TL object.
	void noteSnapshot(MessageSnapshot snapshot);

	[[nodiscard]] bool bound() const;

	// ---- Identity / navigation -------------------------------------------
	[[nodiscard]] AccountId activeAccountId() const override;
	[[nodiscard]] PeerId activePeerId() const override;
	[[nodiscard]] TopicRootId activeTopicRootId() const override;
	void runOnMain(Task task) override;
	[[nodiscard]] QWidget *mainWindow() override;
	void showToast(const QString &text) override;
	void openMessage(PeerId peerId, MsgId msgId) override;

	// ---- Module A: live item lookup, deletion marking, rehydration --------
	[[nodiscard]] std::optional<MessageSnapshot> liveSnapshot(
		PeerId peerId,
		MsgId msgId) const override;
	bool markItemDeleted(
		PeerId peerId,
		MsgId msgId,
		bool deleted,
		TimeId deletedAt) override;
	void requestItemRepaint(PeerId peerId, MsgId msgId) override;
	[[nodiscard]] bool injectDeletedItem(
		PeerId peerId,
		TopicRootId topicRootId,
		const DeletedRecord &record) override;
	void showRevisionsBox(PeerId peerId, MsgId msgId) override;
	void clearDeletedBadges() override;
	[[nodiscard]] QVector<MessageSnapshot> unreadSnapshots(
		PeerId peerId,
		TopicRootId topicRootId,
		int limit) const override;

	// ---- Module B: ghost mode ---------------------------------------------
	[[nodiscard]] MsgId serverReadInboxMaxId(
		PeerId peerId,
		TopicRootId topicRootId) const override;
	[[nodiscard]] int countMessagesAbove(
		PeerId peerId,
		TopicRootId topicRootId,
		MsgId maxId) const override;
	void applyLocalGhostReadTill(
		PeerId peerId,
		TopicRootId topicRootId,
		MsgId maxId) override;
	void setUnreadCount(
		PeerId peerId,
		TopicRootId topicRootId,
		int count) override;
	void sendReadHistory(
		PeerId peerId,
		TopicRootId topicRootId,
		MsgId maxId) override;
	void sendAccountUpdateStatus(bool offline) override;
	void setStoryViewed(PeerId peerId, StoryId maxStoryId) override;

	// ---- Module D/E: AI streaming and UI ----------------------------------
	void pushTranslationToken(const QString &token) override;
	void finishTranslation() override;
	void setTranslationBarVisible(bool visible) override;
	void setComposerText(const QString &text) override;
	[[nodiscard]] QString composerText() const override;
	void blurSensitiveChats(bool blurred) override;
	void setSparkMenusVisible(bool visible) override;
	void setStreamerOverlaysVisible(bool visible) override;

private:
	// ---- Live-state access, guarded by the weak references above ----------
	[[nodiscard]] Main::Session *liveSession() const;
	[[nodiscard]] Window::SessionController *liveController() const;
	// True when the caller is already on the Qt GUI thread, in which case a
	// task must run inline: deferring it would break the synchronous reads
	// that Spark's UI paths perform.
	[[nodiscard]] bool onMainThread() const;

	// The owning account session. Weak because Spark must never keep a session
	// alive, and because a logout must not leave a dangling pointer.
	base::weak_ptr<Main::Session> _session;
	// The window controller and its top-level widget for the owning account.
	base::weak_ptr<Window::SessionController> _controller;
	QPointer<QWidget> _mainWindow;
	QPointer<QWidget> _screenCurtain;
#if defined(SPARK_DESKTOP_BUILD)
	struct WindowContext {
		base::weak_ptr<Window::SessionController> controller;
		QPointer<QWidget> window;
		QPointer<QWidget> curtain;
		rpl::lifetime protection;
	};
	struct InputContext {
		QPointer<QWidget> field;
		std::function<void(QString)> apply;
	};
	std::vector<std::unique_ptr<WindowContext>> _windows;
	std::vector<InputContext> _inputs;
#endif
	std::vector<QPointer<HistoryWidget>> _composers;
	// The live chat screen owning this account's composer, for the
	// translate/prewrite paths that must change the text the user sees.
	QPointer<HistoryWidget> _composer;
#if defined(SPARK_DESKTOP_BUILD)
	// Lifetime of the screenshot-protection reason registered for the bound
	// window. Kept as a member so the reason dies with the binding, not with a
	// temporary producer.
	rpl::lifetime _contentProtectionLifetime;
#endif
	AccountId _accountId = 0;

	// Runtime mirror shared by both build shapes. tdesktop is single-threaded
	// on crl::on_main, but the standalone tests call from arbitrary threads, so
	// every access is guarded.
	mutable std::mutex _mutex;
	PeerId _activePeerId = 0;
	TopicRootId _activeTopicRootId = kNoTopic;
	QString _composerText;
	QString _translationText;
	bool _translationBarVisible = false;
	rpl::variable<bool> _sensitiveBlurred = false;
	bool _sparkMenusVisible = true;
	bool _streamerOverlaysVisible = false;

	std::unordered_map<PeerMsgKey, MessageSnapshot> _snapshots;
	std::unordered_map<PeerMsgKey, TimeId> _deletedMarks;
	std::unordered_map<PeerTopicKey, int> _unreadCounts;
	std::unordered_map<PeerTopicKey, MsgId> _serverReadMax;
	std::unordered_map<PeerTopicKey, MsgId> _localReadMax;
	std::unordered_map<PeerKey, StoryId> _storyReads;
};

// Rehydration seam (Module A.1.3). Only Data::Session owns the machinery for
// creating HistoryItem instances, so the upstream fork installs an injector
// from patches/data_session.cpp.patch. Spark itself never constructs a TL
// object and never mutates an MTP flag. When no injector is installed the
// archived snapshot stays in the adapter's runtime mirror and the view patch
// still renders the deleted indicator.
using DeletedItemInjector = bool (*)(
	PeerId peerId,
	TopicRootId topicRootId,
	const DeletedRecord &record);
void setDeletedItemInjector(DeletedItemInjector injector);

// Standalone builds install the in-memory adapter.
void installStandaloneHostAdapter();

#if defined(SPARK_DESKTOP_BUILD)
void attachAccountHost(Main::Session *session);
[[nodiscard]] HostAdapter *activeDesktopHost();
void registerDesktopComposer(Main::Session *session, HistoryWidget *composer);
void unregisterDesktopComposer(HistoryWidget *composer);
void registerDesktopWindow(Main::Session *session, Window::SessionController *controller);
void unregisterDesktopWindow(Window::SessionController *controller);
void registerDesktopInput(Main::Session *session, ::Ui::InputField *field, std::function<void(QString)> apply);
void unregisterDesktopInput(::Ui::InputField *field);
#endif

void detachAccountHost(AccountId accountId);

// Called by the window controller when the shown chat or forum topic changes,
// so the account adapter follows the chat the user is looking at. No-op for an
// account that is not installed or has been detached.
void setActiveChatForAccount(
	AccountId accountId,
	PeerId peerId,
	TopicRootId topicRootId);

} // namespace Spark
