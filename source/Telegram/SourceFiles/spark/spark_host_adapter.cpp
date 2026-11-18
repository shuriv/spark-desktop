#include "spark/spark_host_adapter.h"

#include "spark/spark_host.h"
#include "spark/spark_types.h"
#include "spark/spark_settings.h"
#include "ui/widgets/fields/input_field.h"
#include <QtCore/QTimer>

#include <QtCore/QCoreApplication>
#include <QtCore/QString>
#include <QtCore/QThread>
#include <QtCore/QVector>

#include <algorithm>
#include <mutex>
#include <utility>
#include <vector>

#include <base/weak_ptr.h> // base::make_weak, used by the session binding

#if defined(SPARK_DESKTOP_BUILD)
// Real upstream tdesktop headers. None of these are referenced by the
// standalone (#else) branch below, so this translation unit builds without a
// tdesktop checkout.
#include "apiwrap.h"
#include "core/application.h"
#include "core/core_screenshot_protection.h"
#include "data/data_channel.h"
#include "data/data_drafts.h"
#include "data/data_forum_topic.h"
#include "data/data_replies_list.h"
#include "data/data_session.h"
#include "data/data_stories.h"
#include "data/data_user.h"
#include "history/history.h"
#include "history/history_item.h"
#include "history/history_widget.h"
#include "history/view/history_view_element.h"
#include "main/main_session.h"
#include "mainwidget.h"
#include "mainwindow.h"
#include "styles/style_widgets.h"
#include "ui/rp_widget.h"
#include <QtWidgets/QApplication>
#include <QtWidgets/QLabel>
#include <QtWidgets/QVBoxLayout>
#include <QtGui/QPainter>
#include <QtGui/QKeyEvent>
#include <QtGui/QMouseEvent>
#include <QtCore/QEvent>
#include "ui/toast/toast.h"
#include "window/window_controller.h"
#include "window/window_history_hider.h"
#include "window/window_session_controller.h"
#include "spark/ui/revisions_box.h"

#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>

#include <crl/crl_on_main.h>
#include <rpl/rpl.h>
#include <rpl/variable.h>
#endif
namespace Spark {
namespace {

std::atomic<DeletedItemInjector> DeletedItemInjectorSlot{ nullptr };

} // namespace

void setDeletedItemInjector(DeletedItemInjector injector) {
	DeletedItemInjectorSlot.store(injector, std::memory_order_release);
}

#if defined(SPARK_DESKTOP_BUILD)
namespace {

class PrivacyCurtain final : public ::Ui::RpWidget {
public:
	explicit PrivacyCurtain(QWidget *parent) : RpWidget(parent) {
		setAttribute(Qt::WA_OpaquePaintEvent);
		setFocusPolicy(Qt::NoFocus);
		parent->installEventFilter(this);
		setGeometry(parent->rect());
		const auto ensureTop = new QTimer(this);
		ensureTop->setInterval(100);
		connect(ensureTop, &QTimer::timeout, this, [this] {
			if (parentWidget() && isVisible()) {
				setGeometry(parentWidget()->rect());
				raise();
			}
		});
		ensureTop->start();
		auto layout = new QVBoxLayout(this);
		layout->setContentsMargins(0, 0, 0, 0);
		auto label = new QLabel(u"Spark privacy mode — Ctrl+Shift+H to exit"_q, this);
		label->setAlignment(Qt::AlignCenter);
		label->setWordWrap(true);
		layout->addWidget(label);
	}

protected:
	void paintEvent(QPaintEvent *) override {
		auto painter = QPainter(this);
		auto background = st::windowBg->c;
		background.setAlpha(255);
		painter.fillRect(rect(), background);
	}
	bool eventFilter(QObject *watched, QEvent *event) override {
		if (watched == parentWidget() && event->type() == QEvent::Resize) {
			setGeometry(parentWidget()->rect());
			raise();
		}
		return RpWidget::eventFilter(watched, event);
	}
	void keyPressEvent(QKeyEvent *event) override { event->accept(); }
	void mousePressEvent(QMouseEvent *event) override { event->accept(); }
};

[[nodiscard]] AccountId AccountIdFor(Main::Session *session) {
	return session
		? static_cast<AccountId>(session->userId().bare)
		: AccountId{ 0 };
}

// Spark keeps peer and message ids as plain integers so that nothing in
// spark_storage.db can influence the wire format; tdesktop wraps the same
// values in its own strong types at the API boundary.
[[nodiscard]] ::PeerId ToTdPeerId(PeerId id) {
	return ::PeerId(static_cast<std::uint64_t>(id));
}

[[nodiscard]] ::MsgId ToTdMsgId(MsgId id) {
	return ::MsgId(static_cast<std::int64_t>(id));
}

// Serialise the original TextWithEntities into the entitiesJson blob that the
// L1 cache and the deleted-message archive carry. This is a runtime mirror of
// the item's entities, not a TL-schema field.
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

// Reconstruct a MessageSnapshot from a live HistoryItem. No MTProto/TL flag is
// read: every value comes from the item's public runtime accessors.
[[nodiscard]] MessageSnapshot SnapshotFromItem(
		AccountId accountId,
		HistoryItem *item) {
	MessageSnapshot snapshot;
	if (!item) {
		return snapshot;
	}
	const auto &text = item->originalText();
	snapshot.accountId = accountId;
	snapshot.peerId = static_cast<PeerId>(item->history()->peer->id.value);
	snapshot.topicRootId = static_cast<TopicRootId>(item->topicRootId().bare);
	snapshot.msgId = static_cast<MsgId>(item->id.bare);
	snapshot.senderId = static_cast<SenderId>(item->from()->id.value);
	snapshot.date = static_cast<TimeId>(item->date());
	// ttlDestroyAt() is the absolute destruction moment, not a period. Only a
	// positive difference is a real period; 0 means "no self-destruct timer",
	// and a deadline already in the past must not become a negative period.
	const auto destroyAt = static_cast<TimeId>(item->ttlDestroyAt());
	snapshot.ttlPeriod = (destroyAt > snapshot.date)
		? (destroyAt - snapshot.date)
		: TimeId{ 0 };
	snapshot.textPlain = text.text;
	snapshot.entitiesJson = SerializeEntities(text);
	return snapshot;
}

} // namespace
#endif

DesktopHostAdapter::DesktopHostAdapter() = default;

DesktopHostAdapter::~DesktopHostAdapter() = default;

void DesktopHostAdapter::bindSession(Main::Session *session) {
#if defined(SPARK_DESKTOP_BUILD)
	if (_session.get() == session) {
		return;
	}
	detach();
	_session = base::make_weak(session);
	setActiveAccountId(AccountIdFor(session));
#else
	Q_UNUSED(session);
#endif
}

void DesktopHostAdapter::detach() {
#if defined(SPARK_DESKTOP_BUILD)
	if (_screenCurtain) {
		_screenCurtain->hide();
		_screenCurtain->deleteLater();
	}
	_contentProtectionLifetime.destroy();
	for (const auto &context : _windows) {
		if (context->curtain) {
			context->curtain->hide();
			context->curtain->deleteLater();
		}
	}
	_windows.clear();
	_inputs.clear();
#endif
	_screenCurtain = nullptr;
	_session = nullptr;
	_controller = nullptr;
	_mainWindow = nullptr;
	_composer = nullptr;
	_composers.clear();
	const std::lock_guard lock(_mutex);
	_accountId = 0;
	_activePeerId = 0;
	_activeTopicRootId = kNoTopic;
	_composerText.clear();
	_translationText.clear();
	_translationBarVisible = false;
	_sensitiveBlurred = false;
	_sparkMenusVisible = true;
	_streamerOverlaysVisible = false;
	_snapshots.clear();
	_deletedMarks.clear();
	_unreadCounts.clear();
	_serverReadMax.clear();
	_localReadMax.clear();
	_storyReads.clear();
}

void DesktopHostAdapter::setController(Window::SessionController *controller) {
#if defined(SPARK_DESKTOP_BUILD)
	_controller = base::make_weak(controller);
	if (controller) {
		_mainWindow = controller->widget().get();
		refreshActiveChatFromController();
	}
	if (controller) { addWindow(controller); }
#else
	Q_UNUSED(controller);
#endif
}

void DesktopHostAdapter::setMainWindow(QWidget *widget) {
	if (widget) {
		_mainWindow = widget;
	}
}

void DesktopHostAdapter::setComposer(HistoryWidget *composer) {
#if defined(SPARK_DESKTOP_BUILD)
	if (!composer) {
		return;
	}
	_composers.erase(std::remove_if(_composers.begin(), _composers.end(),
		[](const auto &value) { return value.isNull(); }), _composers.end());
	if (std::none_of(_composers.begin(), _composers.end(),
		[=](const auto &value) { return value.data() == composer; })) {
		_composers.push_back(composer);
	}
	_composer = composer;
#else
	Q_UNUSED(composer);
#endif
}

void DesktopHostAdapter::removeComposer(HistoryWidget *composer) {
#if defined(SPARK_DESKTOP_BUILD)
	_composers.erase(std::remove_if(_composers.begin(), _composers.end(),
		[=](const auto &value) { return !value || value.data() == composer; }),
		_composers.end());
	if (_composer.data() == composer) {
		_composer = _composers.empty() ? nullptr : _composers.back().data();
		if (_composer) {
			setController(_composer->controller());
		} else {
			_controller = nullptr;
			_mainWindow = nullptr;
		}
	}
#else
	Q_UNUSED(composer);
#endif
}

bool DesktopHostAdapter::ownsWindow(QWidget *window) const {
#if defined(SPARK_DESKTOP_BUILD)
	if (!bound() || !window) { return false; }
	for (const auto &context : _windows) {
		if (!context->controller || !context->window) { continue; }
		for (auto candidate = window; candidate; candidate = candidate->parentWidget()) {
			if (candidate == context->window) { return true; }
		}
	}
	return std::any_of(_composers.begin(), _composers.end(),
		[=](const auto &value) { return value && value->window() == window; });
#else
	return window && _mainWindow.data() == window;
#endif
}

void DesktopHostAdapter::addWindow(Window::SessionController *controller) {
#if defined(SPARK_DESKTOP_BUILD)
	if (!controller || !onMainThread()) { return; }
	_windows.erase(std::remove_if(_windows.begin(), _windows.end(), [](const auto &value) {
		return !value->controller || !value->window;
	}), _windows.end());
	if (std::none_of(_windows.begin(), _windows.end(), [=](const auto &value) {
		return value->controller.get() == controller;
	})) {
		auto context = std::make_unique<WindowContext>();
		context->controller = base::make_weak(controller);
		context->window = controller->widget().get();
		Core::App().screenshotProtection().addContentReason(controller->widget(),
			_sensitiveBlurred.value(), context->protection);
		_windows.push_back(std::move(context));
	}
	QTimer::singleShot(0, controller->widget().get(), [this] {
		if (bound()) { syncPrivacyWindows(); }
	});
#else
	Q_UNUSED(controller);
#endif
}

void DesktopHostAdapter::removeWindow(Window::SessionController *controller) {
#if defined(SPARK_DESKTOP_BUILD)
	for (const auto &context : _windows) {
		if (context->controller.get() == controller && context->curtain) {
			context->curtain->hide();
			context->curtain->deleteLater();
		}
	}
	_windows.erase(std::remove_if(_windows.begin(), _windows.end(), [=](const auto &value) {
		return !value->controller || value->controller.get() == controller || !value->window;
	}), _windows.end());
	if (_controller.get() == controller) {
		_controller = _windows.empty() ? base::weak_ptr<Window::SessionController>() : _windows.back()->controller;
		_mainWindow = _windows.empty() ? nullptr : _windows.back()->window.data();
	}
#else
	Q_UNUSED(controller);
#endif
}

void DesktopHostAdapter::addInputField(::Ui::InputField *field, std::function<void(QString)> apply) {
#if defined(SPARK_DESKTOP_BUILD)
	if (!field || !apply || !onMainThread()) { return; }
	removeInputField(field);
	_inputs.push_back({ field, std::move(apply) });
#else
	Q_UNUSED(field);
	Q_UNUSED(apply);
#endif
}

void DesktopHostAdapter::removeInputField(::Ui::InputField *field) {
#if defined(SPARK_DESKTOP_BUILD)
	_inputs.erase(std::remove_if(_inputs.begin(), _inputs.end(), [=](const auto &input) {
		return !input.field || input.field.data() == field;
	}), _inputs.end());
#else
	Q_UNUSED(field);
#endif
}

void DesktopHostAdapter::syncPrivacyWindows() {
#if defined(SPARK_DESKTOP_BUILD)
	if (!onMainThread() || !bound()) { return; }
	const auto active = _sensitiveBlurred.current() || SparkSettings::streamerMode();
	for (const auto &context : _windows) {
		if (!context->controller || !context->window) { continue; }
		if (active && !context->curtain) {
			context->curtain = new PrivacyCurtain(context->window);
			context->curtain->show();
			context->curtain->raise();
		} else if (!active && context->curtain) {
			context->curtain->hide();
			context->curtain->deleteLater();
			context->curtain = nullptr;
		}
	}
#endif
}

void DesktopHostAdapter::setActiveAccountId(AccountId accountId) {
	const std::lock_guard lock(_mutex);
	_accountId = accountId;
}

void DesktopHostAdapter::setActiveChat(
		PeerId peerId,
		TopicRootId topicRootId) {
	const std::lock_guard lock(_mutex);
	_activePeerId = peerId;
	_activeTopicRootId = topicRootId;
}

void DesktopHostAdapter::refreshActiveChatFromController() {
#if defined(SPARK_DESKTOP_BUILD)
	auto *controller = liveController();
	if (!controller) {
		return;
	}
	// activeChatCurrent() is the controller's own view of the open chat, so it
	// remains correct after a chat switch even before the chat screen pushes
	// setActiveChat().
	const auto active = controller->activeChatCurrent();
	auto *peer = active.peer();
	if (!peer) {
		setActiveChat(0, kNoTopic);
		return;
	}
	const auto topic = active.topic();
	setActiveChat(
		static_cast<PeerId>(peer->id.value),
		topic ? static_cast<TopicRootId>(topic->rootId().bare) : kNoTopic);
#endif
}

void DesktopHostAdapter::noteSnapshot(MessageSnapshot snapshot) {
	if (!snapshot.valid()) {
		return;
	}
	const std::lock_guard lock(_mutex);
	if (!snapshot.accountId) {
		snapshot.accountId = _accountId;
	}
	const PeerMsgKey key{
		snapshot.accountId,
		snapshot.peerId,
		snapshot.msgId,
	};
	_snapshots[key] = std::move(snapshot);
}

bool DesktopHostAdapter::bound() const {
#if defined(SPARK_DESKTOP_BUILD)
	return _session.get() != nullptr;
#else
	return true;
#endif
}

Main::Session *DesktopHostAdapter::liveSession() const {
#if defined(SPARK_DESKTOP_BUILD)
	return _session.get();
#else
	return nullptr;
#endif
}

Window::SessionController *DesktopHostAdapter::liveController() const {
#if defined(SPARK_DESKTOP_BUILD)
	if (onMainThread()) {
		const auto activeWindow = QApplication::activeWindow();
		for (const auto &context : _windows) {
			if (!context->controller || !context->window) { continue; }
			for (auto candidate = activeWindow; candidate; candidate = candidate->parentWidget()) {
				if (candidate == context->window) { return context->controller.get(); }
			}
		}
		for (const auto &value : _composers) {
			if (value && value->window() == activeWindow) {
				return value->controller().get();
			}
		}
	}
	return _controller.get();
#else
	return nullptr;
#endif
}

AccountId DesktopHostAdapter::activeAccountId() const {
	const std::lock_guard lock(_mutex);
	return _accountId;
}

PeerId DesktopHostAdapter::activePeerId() const {
#if defined(SPARK_DESKTOP_BUILD)
	if (onMainThread()) {
		if (const auto controller = liveController()) {
			const auto peer = controller->activeChatCurrent().peer();
			return peer ? static_cast<PeerId>(peer->id.value) : 0;
		}
	}
#endif
	const std::lock_guard lock(_mutex);
	return _activePeerId;
}

TopicRootId DesktopHostAdapter::activeTopicRootId() const {
#if defined(SPARK_DESKTOP_BUILD)
	if (onMainThread()) {
		if (const auto controller = liveController()) {
			const auto topic = controller->activeChatCurrent().topic();
			return topic ? static_cast<TopicRootId>(topic->rootId().bare) : kNoTopic;
		}
	}
#endif
	const std::lock_guard lock(_mutex);
	return _activeTopicRootId;
}

bool DesktopHostAdapter::onMainThread() const {
	const auto *app = QCoreApplication::instance();
	return app && (QThread::currentThread() == app->thread());
}

void DesktopHostAdapter::runOnMain(Task task) {
	if (!task) {
		return;
	}
#if defined(SPARK_DESKTOP_BUILD)
	// Already dispatching on the GUI thread: run inline so that the callers
	// which read a result back (and the standalone tests) keep working.
	if (onMainThread()) {
		task();
		return;
	}
	// Off the GUI thread. The session guard is the lifetime contract: if the
	// account logged out while the task was queued, the callback is skipped
	// instead of touching a dead session or a dead widget.
	crl::on_main(_session, [task = std::move(task)]() mutable {
		task();
	});
#else
	task();
#endif
}

QWidget *DesktopHostAdapter::mainWindow() {
	return _mainWindow.data();
}

void DesktopHostAdapter::showToast(const QString &text) {
#if defined(SPARK_DESKTOP_BUILD)
	if (text.isEmpty()) {
		return;
	}
	// Qualified: `Spark::Ui` exists, so an unqualified Ui::Toast would resolve
	// to the Spark UI namespace instead of the toolkit one.
	::Ui::Toast::Show(text);
#else
	if (text.isEmpty()) {
		return;
	}
#endif
}

void DesktopHostAdapter::openMessage(PeerId peerId, MsgId msgId) {
#if defined(SPARK_DESKTOP_BUILD)
	auto *session = liveSession();
	if (!session || peerId == 0) {
		return;
	}
	// Prefer this account's own window; the active-window fallback stays for
	// the first call before the chat screen has bound its controller.
	if (auto *controller = liveController()) {
		controller->showPeerHistory(
			session->data().peer(ToTdPeerId(peerId)),
			::Window::SectionShow(),
			ToTdMsgId(msgId));
		return;
	}
	if (auto *controller = session->tryResolveWindow()) {
		controller->showPeerHistory(
			session->data().peer(ToTdPeerId(peerId)),
			::Window::SectionShow(),
			ToTdMsgId(msgId));
	}
#else
	if (peerId == 0 || msgId == kNoMsgId) {
		return;
	}
#endif
}

std::optional<MessageSnapshot> DesktopHostAdapter::liveSnapshot(
		PeerId peerId,
		MsgId msgId) const {
	AccountId accountId = 0;
	{
		const std::lock_guard lock(_mutex);
		accountId = _accountId;
	}
#if defined(SPARK_DESKTOP_BUILD)
	if (auto *session = liveSession()) {
		if (auto *item = session->data().message(
				ToTdPeerId(peerId),
				ToTdMsgId(msgId))) {
			return SnapshotFromItem(accountId, item);
		}
	}
#endif
	const std::lock_guard lock(_mutex);
	const auto found = _snapshots.find(PeerMsgKey{ accountId, peerId, msgId });
	if (found == _snapshots.end()) {
		return std::nullopt;
	}
	return found->second;
}

bool DesktopHostAdapter::markItemDeleted(
		PeerId peerId,
		MsgId msgId,
		bool deleted,
		TimeId deletedAt) {
	AccountId accountId = 0;
	{
		const std::lock_guard lock(_mutex);
		accountId = _accountId;
		const PeerMsgKey key{ accountId, peerId, msgId };
		if (deleted) {
			_deletedMarks[key] = deletedAt;
		} else {
			_deletedMarks.erase(key);
		}
	}
#if defined(SPARK_DESKTOP_BUILD)
	// Runtime (non-TL) Spark field mirrored on HistoryItem by the
	// spark/patches/ hook. The wire message is never modified.
	if (auto *session = liveSession()) {
		if (auto *item = session->data().message(
				ToTdPeerId(peerId),
				ToTdMsgId(msgId))) {
			item->setSparkDeleted(deleted, deletedAt);
			return true;
		}
	}
	return false;
#else
	return true;
#endif
}

void DesktopHostAdapter::requestItemRepaint(PeerId peerId, MsgId msgId) {
#if defined(SPARK_DESKTOP_BUILD)
	auto *session = liveSession();
	if (!session) {
		return;
	}
	if (auto *item = session->data().message(
			ToTdPeerId(peerId),
			ToTdMsgId(msgId))) {
		if (auto *view = item->mainView()) {
			view->repaint(); // HistoryView::Element
		}
	}
#else
	if (peerId == 0 || msgId == kNoMsgId) {
		return;
	}
#endif
}

bool DesktopHostAdapter::injectDeletedItem(
		PeerId peerId,
		TopicRootId topicRootId,
		const DeletedRecord &record) {
	const MsgId msgId = record.snapshot.msgId;
	const AccountId accountId = record.snapshot.accountId
		? record.snapshot.accountId
		: activeAccountId();
	{
		const std::lock_guard lock(_mutex);
		const PeerMsgKey key{ accountId, peerId, msgId };
		MessageSnapshot stored = record.snapshot;
		stored.accountId = accountId;
		stored.topicRootId = topicRootId; // keep the rehydrated topic placement
		_snapshots[key] = std::move(stored);
		_deletedMarks[key] = record.deletedAt;
	}
#if defined(SPARK_DESKTOP_BUILD)
	// Only the upstream Data::Session hook can synthesize a HistoryItem and
	// attach it to the correct Data::ForumTopic slice. Spark passes the plain
	// archive record over the injector seam; no TL object is built here.
	auto *injector = DeletedItemInjectorSlot.load(std::memory_order_acquire);
	if (!injector) {
		return record.valid();
	}
	return injector(peerId, topicRootId, record);
#else
	return record.valid();
#endif
}

void DesktopHostAdapter::showRevisionsBox(PeerId peerId, MsgId msgId) {
#if defined(SPARK_DESKTOP_BUILD)
	const auto accountId = activeAccountId();
	QWidget *parent = mainWindow();
	if (auto *controller = liveController()) {
		if (auto *widget = controller->widget().get()) {
			parent = widget;
		}
	}
	Spark::Ui::RevisionsBox::Show(parent, accountId, peerId, msgId);
#else
	if (peerId == 0 || msgId == kNoMsgId) {
		return;
	}
#endif
}

void DesktopHostAdapter::clearDeletedBadges() {
#if defined(SPARK_DESKTOP_BUILD)
	std::vector<std::pair<PeerId, MsgId>> keys;
	{
		const std::lock_guard lock(_mutex);
		keys.reserve(_deletedMarks.size());
		for (const auto &entry : _deletedMarks) {
			keys.emplace_back(entry.first.peerId, entry.first.msgId);
		}
	}
	if (auto *session = liveSession()) {
		for (const auto &[peer, msg] : keys) {
			if (auto *item = session->data().message(
					ToTdPeerId(peer),
					ToTdMsgId(msg))) {
				item->setSparkDeleted(false, 0); // runtime field, not a TL flag
				if (auto *view = item->mainView()) {
					view->repaint(); // HistoryView::Element
				}
			}
		}
	}
#endif
	const std::lock_guard lock(_mutex);
	_deletedMarks.clear();
}

QVector<MessageSnapshot> DesktopHostAdapter::unreadSnapshots(
		PeerId peerId,
		TopicRootId topicRootId,
		int limit) const {
	QVector<MessageSnapshot> result;
	if (limit <= 0) {
		return result;
	}
	AccountId accountId = 0;
	MsgId readMax = 0;
	{
		const std::lock_guard lock(_mutex);
		accountId = _accountId;
		const PeerTopicKey topicKey{ _accountId, peerId, topicRootId };
		if (const auto found = _serverReadMax.find(topicKey);
				found != _serverReadMax.end()) {
			readMax = found->second;
		}
		if (const auto found = _localReadMax.find(topicKey);
				found != _localReadMax.end()) {
			readMax = (std::max)(readMax, found->second);
		}
	}
#if defined(SPARK_DESKTOP_BUILD)
	if (onMainThread()) {
		if (auto *session = liveSession()) {
			if (const auto history = session->data().historyLoaded(
					ToTdPeerId(peerId))) {
				MsgId liveReadMax = readMax;
				if (history->inboxReadTillKnown()) {
					liveReadMax = (std::max)(
						liveReadMax,
						static_cast<MsgId>(history->inboxReadTillId().bare));
				}
				QVector<MessageSnapshot> unread;
				QVector<MessageSnapshot> recent;
				for (const auto &block : history->blocks) {
					if (!block) {
						continue;
					}
					for (const auto &view : block->messages) {
						if (!view) {
							continue;
						}
						HistoryItem *item = view->data();
						if (!item
							|| !item->isRegular()
							|| item->isSparkDeleted()) {
							continue;
						}
						const auto itemTopic = static_cast<TopicRootId>(
							item->topicRootId().bare);
						if (topicRootId != kNoTopic
							&& itemTopic != topicRootId) {
							continue;
						}
						const auto msgId = static_cast<MsgId>(item->id.bare);
						if (msgId <= 0) {
							continue;
						}
						auto snap = SnapshotFromItem(accountId, item);
						if (snap.textPlain.trimmed().isEmpty()) {
							continue;
						}
						if (msgId > liveReadMax && unread.size() < limit) {
							unread.push_back(snap);
						}
						recent.push_back(std::move(snap));
					}
				}
				if (!unread.isEmpty()) {
					return unread;
				}
				if (!recent.isEmpty()) {
					const int fallbackCap = (std::min)(limit, 30);
					if (recent.size() > fallbackCap) {
						recent.erase(
							recent.begin(),
							recent.end() - fallbackCap);
					}
					return recent;
				}
			}
		}
	}
#endif
	const std::lock_guard lock(_mutex);
	for (const auto &[key, snapshot] : _snapshots) {
		if (key.peerId != peerId || snapshot.msgId <= readMax) {
			continue;
		}
		if (topicRootId != kNoTopic && snapshot.topicRootId != topicRootId) {
			continue;
		}
		result.push_back(snapshot);
		if (result.size() >= limit) {
			break;
		}
	}
	return result;
}

MsgId DesktopHostAdapter::serverReadInboxMaxId(
		PeerId peerId,
		TopicRootId topicRootId) const {
	const std::lock_guard lock(_mutex);
	const auto found = _serverReadMax.find(
		PeerTopicKey{ _accountId, peerId, topicRootId });
	return (found == _serverReadMax.end()) ? MsgId{ 0 } : found->second;
}

int DesktopHostAdapter::countMessagesAbove(
		PeerId peerId,
		TopicRootId topicRootId,
		MsgId maxId) const {
	const std::lock_guard lock(_mutex);
	int count = 0;
	for (const auto &[key, snapshot] : _snapshots) {
		if (key.peerId == peerId
			&& snapshot.msgId > maxId
			&& (topicRootId == kNoTopic
				|| snapshot.topicRootId == topicRootId)) {
			++count;
		}
	}
	return count;
}

void DesktopHostAdapter::applyLocalGhostReadTill(
		PeerId peerId,
		TopicRootId topicRootId,
		MsgId maxId) {
	{
		const std::lock_guard lock(_mutex);
		_localReadMax[PeerTopicKey{ _accountId, peerId, topicRootId }] = maxId;
	}
#if defined(SPARK_DESKTOP_BUILD)
	// Local mirror of the ghost watermark. History carries the displayed unread
	// state, so clearing it here clears the badge without any MTP request;
	// per-topic placement stays in Spark's own spark_read_state rows.
	const auto session = liveSession();
	if (!session || !onMainThread()) {
		return;
	}
	if (const auto history = session->data().historyLoaded(ToTdPeerId(peerId))) {
		if (topicRootId == kNoTopic) {
			history->inboxRead(ToTdMsgId(maxId));
		} else if (const auto topic = history->peer->forumTopicFor(ToTdMsgId(topicRootId))) {
			topic->replies()->readTill(ToTdMsgId(maxId));
		}
	}
#else
	Q_UNUSED(peerId);
	Q_UNUSED(topicRootId);
	Q_UNUSED(maxId);
#endif
}

void DesktopHostAdapter::setUnreadCount(
		PeerId peerId,
		TopicRootId topicRootId,
		int count) {
	{
		const std::lock_guard lock(_mutex);
		_unreadCounts[PeerTopicKey{ _accountId, peerId, topicRootId }] = count;
	}
#if defined(SPARK_DESKTOP_BUILD)
	// History::setUnreadCount() owns the displayed counter. Its return value is
	// the same one the dialog list shows, so the badge stays consistent.
	auto *session = liveSession();
	if (!session) {
		return;
	}
	if (auto *history = session->data().historyLoaded(ToTdPeerId(peerId))) {
		if (history->unreadCount() != count) {
			history->setUnreadCount(count);
		}
	}
#else
	Q_UNUSED(peerId);
	Q_UNUSED(topicRootId);
	Q_UNUSED(count);
#endif
}

void DesktopHostAdapter::sendReadHistory(
		PeerId peerId,
		TopicRootId topicRootId,
		MsgId maxId) {
#if defined(SPARK_DESKTOP_BUILD)
	// This is the explicit "read for real" path (Ctrl+R / read-on-reply). It
	// deliberately bypasses the ghost-gated ApiWrap::readServerHistory() and
	// issues the raw MTP request through ApiWrap.
	auto *session = liveSession();
	if (!session) {
		return;
	}
	auto &api = session->api();
	const auto peer = session->data().peer(ToTdPeerId(peerId));
	const auto upto = MTP_int(static_cast<int>(maxId));
	if (const auto channel = peer->asChannel()) {
		api.request(MTPchannels_ReadHistory(
			channel->inputChannel(),
			upto)).send();
	} else {
		api.request(MTPmessages_ReadHistory(
			peer->input(),
			upto)).send();
	}
#else
	Q_UNUSED(maxId);
#endif
	const std::lock_guard lock(_mutex);
	_serverReadMax[PeerTopicKey{ _accountId, peerId, topicRootId }] = maxId;
}

void DesktopHostAdapter::sendAccountUpdateStatus(bool offline) {
#if defined(SPARK_DESKTOP_BUILD)
	auto *session = liveSession();
	if (!session) {
		return;
	}
	session->api().request(
		MTPaccount_UpdateStatus(MTP_bool(offline))).send();
#else
	if (!offline) {
		return;
	}
#endif
}

void DesktopHostAdapter::setStoryViewed(PeerId peerId, StoryId maxStoryId) {
	{
		const std::lock_guard lock(_mutex);
		_storyReads[PeerKey{ _accountId, peerId }] = maxStoryId;
	}
#if defined(SPARK_DESKTOP_BUILD)
	// Local-only view state on Data::Stories: setSparkLocalReadTill() advances
	// the read watermark and repaints the rings without queueing any
	// MTPstories_* request (only markAsRead() reaches sendMarkAsReadRequests).
	auto *session = liveSession();
	if (!session) {
		return;
	}
	session->data().stories().setSparkLocalReadTill(peerId, maxStoryId);
#endif
}

void DesktopHostAdapter::pushTranslationToken(const QString &token) {
	const std::lock_guard lock(_mutex);
	_translationText += token;
}

void DesktopHostAdapter::finishTranslation() {
	const std::lock_guard lock(_mutex);
	_translationText.clear();
}

void DesktopHostAdapter::setTranslationBarVisible(bool visible) {
#if defined(SPARK_DESKTOP_BUILD)
	if (!liveSession()) {
		return;
	}
#else
	Q_UNUSED(visible);
#endif
	const std::lock_guard lock(_mutex);
	_translationBarVisible = visible;
}

void DesktopHostAdapter::setComposerText(const QString &text) {
	{
		const std::lock_guard lock(_mutex);
		_composerText = text;
	}
#if defined(SPARK_DESKTOP_BUILD)
	if (!onMainThread()) {
		runOnMain([this, text] { setComposerText(text); });
		return;
	}
	const auto activeWindow = QApplication::activeWindow();
	for (const auto &input : _inputs) {
		if (input.field && input.field->isVisible() && input.field->window() == activeWindow) {
			input.apply(text);
			return;
		}
	}
	for (const auto &composer : _composers) {
		if (composer && composer->window() == activeWindow) {
			composer->setComposerText(text);
			return;
		}
	}
#endif
}

QString DesktopHostAdapter::composerText() const {
#if defined(SPARK_DESKTOP_BUILD)
	if (onMainThread()) {
		const auto activeWindow = QApplication::activeWindow();
		for (const auto &input : _inputs) {
			if (input.field && input.field->isVisible() && input.field->window() == activeWindow) {
				return static_cast<::Ui::InputField*>(input.field.data())->getLastText();
			}
		}
		for (const auto &composer : _composers) {
			if (composer && composer->window() == activeWindow) {
				return composer->composerText();
			}
		}
	}
	// Fallback for the window between session binding and chat-screen binding:
	// the live draft already holds what the field last saved.
	if (auto *session = liveSession()) {
		if (const auto history = session->data().historyLoaded(
				ToTdPeerId(activePeerId()))) {
			const auto topic = ::MsgId(activeTopicRootId());
			if (const auto draft = history->localDraft(topic, ::PeerId())) {
				return draft->textWithTags.text;
			}
		}
	}
#endif
	const std::lock_guard lock(_mutex);
	return _composerText;
}

void DesktopHostAdapter::blurSensitiveChats(bool blurred) {
	_sensitiveBlurred = blurred;
	syncPrivacyWindows();
}

void DesktopHostAdapter::setSparkMenusVisible(bool visible) {
	const std::lock_guard lock(_mutex);
	_sparkMenusVisible = visible;
}

void DesktopHostAdapter::setStreamerOverlaysVisible(bool visible) {
	const std::lock_guard lock(_mutex);
	_streamerOverlaysVisible = visible;
}

void installStandaloneHostAdapter() {
	static DesktopHostAdapter adapter;
	installHostAdapter(&adapter);
}

#if defined(SPARK_DESKTOP_BUILD)
namespace {

// One adapter per account, not per window: the account is the isolation unit
// the privacy side needs. Which window is bound last is UI context only, so a
// newly shown window simply retargets the adapter's composer and controller.
std::mutex AdaptersMutex;
std::unordered_map<AccountId, DesktopHostAdapter *> Adapters;

[[nodiscard]] HostAdapter *ResolveAccountAdapter(AccountId accountId) {
	const auto guard = std::lock_guard(AdaptersMutex);
	const auto found = Adapters.find(accountId);
	return (found != Adapters.end() && found->second && found->second->bound())
		? found->second
		: nullptr;
}

void RegisterHostResolverOnce() {
	static const auto once = [] {
		installHostResolver(&ResolveAccountAdapter);
		return true;
	}();
	Q_UNUSED(once);
}

} // namespace

void attachAccountHost(Main::Session *session) {
	if (!session) {
		return;
	}
	RegisterHostResolverOnce();
	const auto accountId = AccountIdFor(session);
	DesktopHostAdapter *adapter = nullptr;
	{
		const auto guard = std::lock_guard(AdaptersMutex);
		auto &slot = Adapters[accountId];
		if (!slot) {
			slot = new DesktopHostAdapter();
		}
		adapter = slot;
	}
	adapter->bindSession(session);
}

HostAdapter *activeDesktopHost() {
	if (!QCoreApplication::instance()
		|| QThread::currentThread() != QCoreApplication::instance()->thread()) {
		return nullptr;
	}
	const auto activeWindow = QApplication::activeWindow();
	const auto guard = std::lock_guard(AdaptersMutex);
	for (const auto &[id, adapter] : Adapters) {
		if (adapter && adapter->ownsWindow(activeWindow)) {
			return adapter;
		}
	}
	return nullptr;
}

void registerDesktopComposer(Main::Session *session, HistoryWidget *composer) {
	if (!session || !composer) {
		return;
	}
	attachAccountHost(session);
	const auto accountId = AccountIdFor(session);
	auto *adapter = static_cast<DesktopHostAdapter*>(ResolveAccountAdapter(accountId));
	if (!adapter) {
		return;
	}
	adapter->setController(composer->controller());
	adapter->setMainWindow(composer->controller()->widget().get());
	adapter->setComposer(composer);
	adapter->refreshActiveChatFromController();
}

void unregisterDesktopComposer(HistoryWidget *composer) {
	if (!composer) {
		return;
	}
	std::vector<DesktopHostAdapter*> adapters;
	{
		const auto guard = std::lock_guard(AdaptersMutex);
		for (const auto &[id, adapter] : Adapters) {
			if (adapter) {
				adapters.push_back(adapter);
			}
		}
	}
	for (const auto adapter : adapters) {
		adapter->removeComposer(composer);
	}
}

void registerDesktopWindow(Main::Session *session, Window::SessionController *controller) {
	if (!session || !controller) { return; }
	attachAccountHost(session);
	const auto adapter = static_cast<DesktopHostAdapter*>(ResolveAccountAdapter(AccountIdFor(session)));
	if (adapter) { adapter->setController(controller); }
}

void unregisterDesktopWindow(Window::SessionController *controller) {
	std::vector<DesktopHostAdapter*> adapters;
	{
		const auto lock = std::lock_guard(AdaptersMutex);
		for (const auto &[id, adapter] : Adapters) { if (adapter) { adapters.push_back(adapter); } }
	}
	for (const auto adapter : adapters) { adapter->removeWindow(controller); }
}

void registerDesktopInput(Main::Session *session, ::Ui::InputField *field, std::function<void(QString)> apply) {
	if (!session || !field) { return; }
	attachAccountHost(session);
	const auto adapter = static_cast<DesktopHostAdapter*>(ResolveAccountAdapter(AccountIdFor(session)));
	if (adapter) { adapter->addInputField(field, std::move(apply)); }
}

void unregisterDesktopInput(::Ui::InputField *field) {
	std::vector<DesktopHostAdapter*> adapters;
	{
		const auto lock = std::lock_guard(AdaptersMutex);
		for (const auto &[id, adapter] : Adapters) { if (adapter) { adapters.push_back(adapter); } }
	}
	for (const auto adapter : adapters) { adapter->removeInputField(field); }
}

void detachAccountHost(AccountId accountId) {
	DesktopHostAdapter *adapter = nullptr;
	{
		const auto guard = std::lock_guard(AdaptersMutex);
		const auto found = Adapters.find(accountId);
		if (found == Adapters.end() || !found->second) {
			return;
		}
		adapter = found->second;
	}
	// The account is gone. Detaching clears the session, controller, composer
	// and window references, the cached runtime state and the screen curtain,
	// and the resolver stops answering for this account, so no later lookup can
	// reach a dead session.
	adapter->detach();
}

void setActiveChatForAccount(
		AccountId accountId,
		PeerId peerId,
		TopicRootId topicRootId) {
	const auto guard = std::lock_guard(AdaptersMutex);
	const auto found = Adapters.find(accountId);
	if (found != Adapters.end() && found->second) {
		found->second->setActiveChat(peerId, topicRootId);
	}
}
#else
void detachAccountHost(AccountId) {
}

void setActiveChatForAccount(AccountId, PeerId, TopicRootId) {
}
#endif

} // namespace Spark
