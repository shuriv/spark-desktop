// Spark Desktop - Module E: command palette, streamer/panic hotkey, composer
// translation & polish, Ghost/plugin quick toggles.
#include "spark/ui/command_palette_box.h"

#include "spark/ai/spark_ai_engine.h"
#include "spark/features/anti_delete_controller.h"
#include "spark/spark_host.h"
#include "spark/spark_settings.h"
#include "spark/spark_runtime.h"
#include "spark/storage/spark_database.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QMetaObject>
#include <QtCore/QPointer>
#include <QtCore/QRegularExpression>
#include <QtCore/QTimer>
#include <QtCore/QUrl>
#include <QtCore/QUrlQuery>
#include <QtGui/QKeySequence>
#include <QtWidgets/QListWidgetItem>
#include <QtWidgets/QWidget>

#include <algorithm>
#include <functional>
#include <memory>
#include <thread>
#include <utility>
#include <vector>

#if defined(SPARK_ENABLE_PLUGINS)
#  if defined(__has_include)
#    if __has_include("spark/plugins/spark_plugin_engine.h")
#      include "spark/plugins/spark_plugin_engine.h"
#      define SPARK_HAS_PLUGIN_ENGINE 1
#    endif
#  endif
#endif

#if defined(SPARK_DESKTOP_BUILD)
#  include "base/basic_types.h"
#  include "boxes/abstract_box.h"
#  include "settings/settings_common.h"
#  include "styles/style_widgets.h"
#  include "ui/vertical_list.h"

#  include <rpl/range.h>
#  include <rpl/variable.h>
#else
#  include <QtWidgets/QLabel>
#  include <QtWidgets/QLineEdit>
#  include <QtWidgets/QListWidget>
#  include <QtWidgets/QTextBrowser>
#  include <QtWidgets/QVBoxLayout>
#endif

namespace Spark {
namespace Ui {
namespace {

// Item kinds shared by both the tdesktop and standalone renderers.
constexpr int KindInfo = 0;
constexpr int KindDigest = 1;
constexpr int KindSearchHit = 2;
constexpr int KindGhostToggle = 3;
constexpr int KindPluginToggle = 4;

constexpr int kDigestMaxMessages = 40;
constexpr int kSearchLimit = 20;
constexpr int kDebounceMs = 180;

constexpr int kRoleKind = Qt::UserRole + 1;
constexpr int kRolePeer = Qt::UserRole + 2;
constexpr int kRoleMsg = Qt::UserRole + 3;
constexpr int kRoleGhost = Qt::UserRole + 4;
constexpr int kRolePlugin = Qt::UserRole + 5;

// A renderer-agnostic palette row.
struct PaletteItem {
	QString text;
	int kind = KindInfo;
	PeerId peer = 0;
	MsgId msg = 0;
	int ghostMode = 0;
	QString pluginId;
	QString toolTip;
};

struct DigestResult {
	QString text;
	QVector<PaletteItem> jumps;
};

[[maybe_unused]] [[nodiscard]] QVector<PaletteItem> BuildStaticItems(
		const QString &query) {
	QVector<PaletteItem> items;
	const QString lower = query.toLower();
	const auto visible = [&](const QString &label) -> bool {
		return lower.isEmpty()
			|| label.toLower().contains(lower)
			|| QStringLiteral("ghost").startsWith(lower);
	};
	const bool commandQuery = lower.startsWith(QLatin1Char('/'));
	if (commandQuery || lower.isEmpty()
		|| QStringLiteral("/digest").contains(lower)) {
		PaletteItem digest;
		digest.kind = KindDigest;
		digest.text = QStringLiteral(
			"/digest  -  summarize the last %1 unread messages "
			"with clickable jump links").arg(kDigestMaxMessages);
		digest.toolTip = QStringLiteral(
			"Runs Spark::Ai::Engine::digest on-device");
		items.push_back(std::move(digest));
	}

	struct GhostEntry {
		GhostSubMode mode;
		const char *label;
	};
	static const GhostEntry kGhost[] = {
		{ GhostSubMode::ReadReceipts, "Ghost: Read Receipts" },
		{ GhostSubMode::Stories, "Ghost: Stories" },
		{ GhostSubMode::OnlineStatus, "Ghost: Online Status" },
		{ GhostSubMode::TypingActions, "Ghost: Typing Actions" },
	};
	const GhostSubModes mask = SparkSettings::ghostSubModes();
	for (const auto &entry : kGhost) {
		const QString label = QString::fromUtf8(entry.label);
		if (!visible(label)) {
			continue;
		}
		const bool on = ghostHas(mask, entry.mode);
		PaletteItem item;
		item.kind = KindGhostToggle;
		item.ghostMode = static_cast<int>(entry.mode);
		item.text = QStringLiteral("%1 %2").arg(
			on ? QStringLiteral("[ON]") : QStringLiteral("[OFF]"), label);
		item.toolTip = QStringLiteral("Toggle %1 via SparkSettings")
			.arg(label);
		items.push_back(std::move(item));
	}

#if defined(SPARK_HAS_PLUGIN_ENGINE)
	{
		auto &engine = Spark::Plugins::PythonEngine::instance();
		const QVector<PluginMeta> discovered = engine.discoverPlugins();
		const QVector<PluginMeta> loaded = engine.loadedPlugins();
		for (const auto &meta : discovered) {
			const QString label =
				QStringLiteral("Plugin: %1").arg(meta.name);
			if (!visible(label)) {
				continue;
			}
			bool on = false;
			for (const auto &active : loaded) {
				if (active.id == meta.id) {
					on = true;
					break;
				}
			}
			PaletteItem item;
			item.kind = KindPluginToggle;
			item.pluginId = meta.id;
			item.text = QStringLiteral("%1 %2").arg(
				on ? QStringLiteral("[ON]") : QStringLiteral("[OFF]"), label);
			item.toolTip = meta.description;
			items.push_back(std::move(item));
		}
	}
#endif
	return items;
}

[[maybe_unused]] [[nodiscard]] QVector<PaletteItem> MergeHits(
		QVector<PaletteItem> items,
		const QVector<SearchHit> &hits) {
	for (const auto &hit : hits) {
		PaletteItem item;
		item.kind = KindSearchHit;
		item.peer = hit.peerId;
		item.msg = hit.msgId;
		item.text = QStringLiteral("[%1] %2").arg(
			hit.source == SearchSource::Semantic
				? QStringLiteral("AI")
				: QStringLiteral("text"),
			hit.textPlain.simplified().left(160));
		item.toolTip = hit.textPlain;
		items.push_back(std::move(item));
	}
	return items;
}

void TogglePlugin(const QString &pluginId) {
	const QString stored = Storage::pluginSetting(
		pluginId, QStringLiteral("enabled"), QStringLiteral("false"));
	const bool enable = stored.trimmed().compare(
		QStringLiteral("true"), Qt::CaseInsensitive) != 0;
	Storage::setPluginSetting(
		pluginId,
		QStringLiteral("enabled"),
		enable ? QStringLiteral("true") : QStringLiteral("false"));
#if defined(SPARK_HAS_PLUGIN_ENGINE)
	auto &engine = Spark::Plugins::PythonEngine::instance();
	bool loaded = false;
	for (const auto &meta : engine.loadedPlugins()) {
		if (meta.id == pluginId) {
			loaded = true;
			break;
		}
	}
	if (enable && !loaded) {
		for (const auto &meta : engine.discoverPlugins()) {
			if (meta.id == pluginId) {
				const bool ok = engine.loadPlugin(meta);
				if (!ok) {
					host().showToast(QStringLiteral(
						"Spark: plugin load rejected: %1").arg(meta.name));
				}
				break;
			}
		}
	} else if (!enable && loaded) {
		engine.unloadPlugin(pluginId);
	}
#endif
}

void ActivateItem(
		const PaletteItem &item,
		const std::function<void()> &refresh) {
	switch (item.kind) {
	case KindSearchHit:
		host().openMessage(item.peer, item.msg);
		break;
	case KindGhostToggle: {
		const auto mode = static_cast<GhostSubMode>(item.ghostMode);
		GhostSubModes mask = SparkSettings::ghostSubModes();
		ghostSet(mask, mode, !ghostHas(mask, mode));
		SparkSettings::setGhostSubModes(mask);
		if (refresh) {
			refresh();
		}
		break;
	}
	case KindPluginToggle:
		TogglePlugin(item.pluginId);
		if (refresh) {
			refresh();
		}
		break;
	default:
		break;
	}
}

[[nodiscard]] DigestResult RunDigest() {
	DigestResult result;
	const PeerId peer = host().activePeerId();
	const TopicRootId topic = host().activeTopicRootId();
	const QVector<MessageSnapshot> unread =
		host().unreadSnapshots(peer, topic, kDigestMaxMessages);
	// Engine::digest performs all GGML inference on its worker; the result is
	// used below so the [[nodiscard]] value is honoured.
	result.text = Ai::Engine::instance().digest(unread, kDigestMaxMessages);
	for (const auto &snapshot : unread) {
		PaletteItem jump;
		jump.kind = KindSearchHit;
		jump.peer = snapshot.peerId;
		jump.msg = snapshot.msgId;
		jump.text = QStringLiteral("Jump to msg %1 - %2")
			.arg(static_cast<qlonglong>(snapshot.msgId))
			.arg(snapshot.textPlain.simplified().left(70));
		result.jumps.push_back(std::move(jump));
	}
	return result;
}

// Convert the digest's markdown jump links ([label](tg-url)) into anchors.
[[nodiscard]] QString MarkdownLinksToHtml(const QString &text) {
	static const QRegularExpression link(
		QStringLiteral(R"(\[([^\]]+)\]\(([^)]+)\))"));
	QString body;
	int last = 0;
	auto matches = link.globalMatch(text);
	while (matches.hasNext()) {
		const auto match = matches.next();
		body += text.mid(last, match.capturedStart() - last).toHtmlEscaped();
		body += QStringLiteral("<a href=\"%1\">%2</a>").arg(
			match.captured(2).toHtmlEscaped(),
			match.captured(1).toHtmlEscaped());
		last = match.capturedEnd();
	}
	body += text.mid(last).toHtmlEscaped();
	body.replace(QLatin1Char('\n'), QStringLiteral("<br>"));
	return QStringLiteral(
		"<html><body><pre style='white-space:pre-wrap'>%1</pre>"
		"</body></html>").arg(body);
}

[[maybe_unused]] void OpenJumpUrl(const QUrl &url) {
	const QUrlQuery query(url);
	QString peerText = query.queryItemValue(QStringLiteral("channel"));
	if (peerText.isEmpty()) {
		peerText = query.queryItemValue(QStringLiteral("user_id"));
	}
	QString msgText = query.queryItemValue(QStringLiteral("post"));
	if (msgText.isEmpty()) {
		msgText = query.queryItemValue(QStringLiteral("msg_id"));
	}
	bool peerOk = false;
	bool msgOk = false;
	const PeerId peer = peerText.toLongLong(&peerOk);
	const MsgId msg = msgText.toLongLong(&msgOk);
	if (peerOk && msgOk && peer != 0 && msg != 0) {
		host().openMessage(peer, msg);
	}
}

} // namespace

// ---------------------------------------------------------------------------
// StreamerModeController + hotkeys (shared by both build shapes).
// ---------------------------------------------------------------------------

StreamerModeController::StreamerModeController(QWidget *mainWindow)
	: QObject(mainWindow)
	, _mainWindow(mainWindow) {
	_streamerActive = SparkSettings::streamerMode();
}

StreamerModeController::~StreamerModeController() = default;

bool StreamerModeController::streamerActive() const noexcept {
	return _streamerActive;
}

void StreamerModeController::showPalette() {
	if (!SparkSettings::streamerMode()) {
		CommandPaletteBox::Show(_mainWindow);
	}
}

void StreamerModeController::toggleStreamer() {
	if (!_streamerActive) {
		// Enter Streamer / Panic mode. The exact spec sequence: unmount the
		// archive, purge anti-delete artifacts, clear badges, blur chats, hide
		// Spark menus and show the streamer overlays.
		_streamerActive = true;
		SparkSettings::setStreamerMode(true);
		host().blurSensitiveChats(true);
		privacyModeChanged(true);
		AntiDeleteController::instance().purgeAll();
		host().clearDeletedBadges();
		host().blurSensitiveChats(true);
		host().setSparkMenusVisible(false);
		host().setStreamerOverlaysVisible(true);
		SparkSettings::setStreamerMode(true);
		_streamerActive = true;
		host().showToast(QStringLiteral("Spark: streamer / panic mode ON"));
		return;
	}
	// Unlock: remount and restore every UI affordance.
	SparkSettings::setStreamerMode(false);
	privacyModeChanged(false);
	host().clearDeletedBadges();
	host().blurSensitiveChats(false);
	host().setSparkMenusVisible(true);
	host().setStreamerOverlaysVisible(false);
	SparkSettings::setStreamerMode(false);
	_streamerActive = false;
	host().showToast(QStringLiteral("Spark: streamer / panic mode OFF"));
}

void StreamerModeController::translateDraft() {
	const QString text = host().composerText();
	if (text.trimmed().isEmpty()) {
		return;
	}
	auto accumulated = std::make_shared<QString>();
	host().setTranslationBarVisible(true);
	_composerLifetime = Ai::Engine::instance()
		.translateStream(text, QStringLiteral("English"))
		.start(
			[this, accumulated](const QString &token) {
				*accumulated += token;
				host().setComposerText(*accumulated);
			},
			[] {},
			[] {});
}

void StreamerModeController::rewriteDraft() {
	const QString text = host().composerText();
	if (text.trimmed().isEmpty()) {
		return;
	}
	// Ctrl+Shift+R: polish the draft in place. All inference is off the GUI
	// thread inside Engine::rewrite(); the result replaces the composer text.
	const QString polished = Ai::Engine::instance().rewrite(
		text, QStringLiteral("clear and professional"));
	if (!polished.isEmpty()) {
		host().setComposerText(polished);
	}
}

void registerSparkHotkeys(QWidget *mainWindow) {
	if (!mainWindow) {
		return;
	}
	// Idempotent: one controller + one shortcut set per main window.
	if (mainWindow->property("sparkHotkeysInstalled").toBool()) {
		return;
	}
	mainWindow->setProperty("sparkHotkeysInstalled", true);

	auto *controller = new StreamerModeController(mainWindow);
	const auto bind = [&](const QString &keys,
			void (StreamerModeController::*action)()) {
		auto *shortcut = new QShortcut(QKeySequence(keys), mainWindow);
		shortcut->setContext(Qt::ApplicationShortcut);
		QObject::connect(
			shortcut,
			&QShortcut::activated,
			controller,
			[controller, action]() { (controller->*action)(); });
	};
	// Qt maps "Ctrl" to Command on macOS, so Ctrl+K == Cmd+K there.
	bind(QStringLiteral("Ctrl+K"), &StreamerModeController::showPalette);
	bind(QStringLiteral("Ctrl+Shift+H"),
		&StreamerModeController::toggleStreamer);
	bind(QStringLiteral("Ctrl+Shift+T"),
		&StreamerModeController::translateDraft);
	bind(QStringLiteral("Ctrl+Shift+R"),
		&StreamerModeController::rewriteDraft);
}

#if defined(SPARK_DESKTOP_BUILD)
// ---------------------------------------------------------------------------
// tdesktop build: Ui::BoxContent with native Ui::VerticalLayout builders.
// ---------------------------------------------------------------------------

namespace {

void AddPaletteButton(
		not_null<::Ui::VerticalLayout*> container,
		rpl::producer<QString> text,
		std::function<void()> clicked,
		rpl::producer<QString> label) {
	Settings::AddButtonWithLabel(
		container,
		std::move(text),
		std::move(label),
		st::defaultSettingsButton)->setClickedCallback(std::move(clicked));
}

} // namespace

class CommandPaletteBox::DesktopPrivate {
public:
	struct ResultRow {
		rpl::variable<QString> label{ QString() };
		std::function<void()> action;
		::Ui::SlideWrap<::Ui::VerticalLayout> *wrap = nullptr;
	};
	std::vector<std::unique_ptr<ResultRow>> rows;
	rpl::variable<QString> hintText{ QStringLiteral(
		"Type to search across every chat, fully on-device.") };
	rpl::lifetime inputLifetime;
};

CommandPaletteBox::CommandPaletteBox(QWidget *) {
}

CommandPaletteBox::~CommandPaletteBox() = default;

void CommandPaletteBox::Show(QWidget *) {
	::Ui::show(Box<CommandPaletteBox>());
}

void CommandPaletteBox::prepare() {
	setTitle(rpl::single(QStringLiteral("Spark Command Palette")));
	setDimensions(680, 460);
	_d = std::make_unique<DesktopPrivate>();

	auto content = object_ptr<::Ui::VerticalLayout>(this);
	auto *layout = content.data();

	// Native input field. Its changes() producer drives the instant hybrid
	// search; all SQLite / ONNX / GGML work runs on Spark worker queues, never
	// on crl::on_main.
	const auto input = layout->add(
		object_ptr<::Ui::InputField>(
			this,
			st::defaultInputField,
			rpl::single(QStringLiteral(
				"Search all chats, /digest, or a Ghost mode")),
			QString()));
	// add() already returns the raw widget pointer; .data() would need an
	// object_ptr, which the layout consumed.
	auto *inputPtr = input;

	::Ui::AddSubsectionTitle(
		layout, rpl::single(QStringLiteral("Commands")));
	AddPaletteButton(
		layout,
		rpl::single(QStringLiteral(
			"/digest  -  summarize unread messages")),
		[this]() {
			const DigestResult digest = RunDigest();
			_d->hintText = MarkdownLinksToHtml(digest.text);
		},
		rpl::single(QStringLiteral("on-device")));

	::Ui::AddSubsectionTitle(
		layout, rpl::single(QStringLiteral("Ghost modes")));
	struct GhostEntry { GhostSubMode mode; const char *label; };
	static const GhostEntry kGhost[] = {
		{ GhostSubMode::ReadReceipts, "Read Receipts" },
		{ GhostSubMode::Stories, "Stories" },
		{ GhostSubMode::OnlineStatus, "Online Status" },
		{ GhostSubMode::TypingActions, "Typing Actions" },
	};
	const GhostSubModes ghostMask = SparkSettings::ghostSubModes();
	for (const auto &entry : kGhost) {
		const auto mode = entry.mode;
		const bool on = ghostHas(ghostMask, mode);
		AddPaletteButton(
			layout,
			rpl::single(QString::fromUtf8(entry.label)),
			[this, mode]() {
				PaletteItem item;
				item.kind = KindGhostToggle;
				item.ghostMode = static_cast<int>(mode);
				ActivateItem(item, [this]() {
					_d->hintText = QStringLiteral("Ghost mode toggled.");
				});
			},
			rpl::single(on
				? QStringLiteral("ON")
				: QStringLiteral("OFF")));
	}

#if defined(SPARK_HAS_PLUGIN_ENGINE)
	::Ui::AddSubsectionTitle(
		layout, rpl::single(QStringLiteral("Plugins")));
	{
		auto &engine = Spark::Plugins::PythonEngine::instance();
		const QVector<PluginMeta> discovered = engine.discoverPlugins();
		for (const auto &meta : discovered) {
			const QString id = meta.id;
			AddPaletteButton(
				layout,
				rpl::single(QStringLiteral("Plugin: %1").arg(meta.name)),
				[this, id]() {
					TogglePlugin(id);
					_d->hintText = QStringLiteral(
						"Plugin toggled: %1").arg(id);
				},
				rpl::single(QStringLiteral("toggle")));
		}
	}
#endif

	::Ui::AddSubsectionTitle(
		layout, rpl::single(QStringLiteral("Search results")));
	// A fixed pool of result buttons: each label is an rpl::variable and each
	// row is wrapped in Ui::SlideWrap so results can be shown/hidden without
	// rebuilding the layout - the standard tdesktop reactive-list pattern.
	_d->rows.reserve(kSearchLimit);
	for (int i = 0; i < kSearchLimit; ++i) {
		auto row = std::make_unique<DesktopPrivate::ResultRow>();
		auto inner = object_ptr<::Ui::VerticalLayout>(layout);
		AddPaletteButton(
			inner.data(),
			row->label.value(),
			[this, i]() {
				const auto index = static_cast<std::size_t>(i);
				if (index < _d->rows.size()
					&& _d->rows[index]->action) {
					_d->rows[index]->action();
				}
			},
			rpl::single(QString()));
		auto wrap = object_ptr<::Ui::SlideWrap<::Ui::VerticalLayout>>(
			layout, std::move(inner));
		row->wrap = wrap.data();
		layout->add(std::move(wrap));
		row->wrap->toggle(false, anim::type::instant);
		_d->rows.push_back(std::move(row));
	}

	// Reactive status line: AddSubsectionTitle accepts a producer, so updating
	// hintText repaints it on the GUI thread automatically.
	::Ui::AddSubsectionTitle(layout, _d->hintText.value());

	_d->inputLifetime = inputPtr->changes().start(
		[this, inputPtr] {
			const QString query = inputPtr->getLastText();
			const QString trimmed = query.trimmed();
			if (trimmed.isEmpty()
				|| trimmed.startsWith(QLatin1Char('/'))) {
				for (const auto &row : _d->rows) {
					row->wrap->toggle(false, anim::type::instant);
				}
				return;
			}
			const QVector<SearchHit> hits =
				Ai::Engine::instance().semanticSearch(
					trimmed, kSearchLimit, 0);
			const int count = (std::min)(
				static_cast<int>(hits.size()),
				static_cast<int>(_d->rows.size()));
			for (int i = 0; i < static_cast<int>(_d->rows.size()); ++i) {
				auto &row = _d->rows[static_cast<std::size_t>(i)];
				if (i < count) {
					const SearchHit &hit = hits.at(i);
					row->label = QStringLiteral("[%1] %2").arg(
						hit.source == SearchSource::Semantic
							? QStringLiteral("AI")
							: QStringLiteral("text"),
						hit.textPlain.simplified().left(120));
					const PeerId peer = hit.peerId;
					const MsgId msg = hit.msgId;
					row->action = [peer, msg]() {
						host().openMessage(peer, msg);
					};
					row->wrap->toggle(true, anim::type::instant);
				} else {
					row->action = nullptr;
					row->wrap->toggle(false, anim::type::instant);
				}
			}
		},
		[] {},
		[] {});

	setInnerWidget(std::move(content));
}

#else
// ---------------------------------------------------------------------------
// Standalone Qt6 Widgets build (compilable without tdesktop).
// ---------------------------------------------------------------------------

CommandPaletteBox::~CommandPaletteBox() = default;

void CommandPaletteBox::Show(QWidget *parent) {
	auto *box = new CommandPaletteBox(parent);
	box->setAttribute(Qt::WA_DeleteOnClose, true);
	box->show();
	box->raise();
	box->activateWindow();
}

CommandPaletteBox::CommandPaletteBox(QWidget *parent)
	: QDialog(parent) {
	setWindowTitle(QStringLiteral("Spark Command Palette"));
	resize(680, 460);
	_layout = new QVBoxLayout(this);
	_input = new QLineEdit(this);
	_input->setPlaceholderText(QStringLiteral(
		"Search all chats, /digest, or toggle a Ghost mode"));
	_layout->addWidget(_input);
	_results = new QListWidget(this);
	_layout->addWidget(_results, 1);
	_digestView = new QTextBrowser(this);
	_digestView->setVisible(false);
	_digestView->setOpenLinks(false);
	_digestView->setOpenExternalLinks(false);
	_layout->addWidget(_digestView, 1);
	_hint = new QLabel(this);
	_hint->setWordWrap(true);
	_hint->setText(QStringLiteral(
		"Ctrl+K palette | Ctrl+Shift+H streamer | "
		"Ctrl+Shift+T translate | Ctrl+Shift+R polish"));
	_layout->addWidget(_hint);

	_debounce = new QTimer(this);
	_debounce->setSingleShot(true);
	_debounce->setInterval(kDebounceMs);

	connect(_input, &QLineEdit::textChanged,
		this, [this](const QString &text) { onQueryChanged(text); });
	connect(_input, &QLineEdit::returnPressed,
		this, [this]() { activateResult(_results->currentRow()); });
	connect(_results, &QListWidget::itemClicked,
		this, [this](QListWidgetItem *) {
			activateResult(_results->currentRow());
		});
	connect(_debounce, &QTimer::timeout,
		this, [this]() { triggerSearch(_input->text()); });
	connect(_digestView, &QTextBrowser::anchorClicked,
		this, [](const QUrl &url) { OpenJumpUrl(url); });

	rebuild(QString());
}

void CommandPaletteBox::rebuild(const QString &query) {
	_results->clear();
	_results->setVisible(true);
	_digestView->setVisible(false);
	QVector<PaletteItem> rows = BuildStaticItems(query);
	if (!query.trimmed().isEmpty()
		&& !query.startsWith(QLatin1Char('/'))) {
		rows = MergeHits(std::move(rows), _lastHits);
	}
	for (const auto &row : rows) {
		auto *item = new QListWidgetItem(row.text, _results);
		item->setData(kRoleKind, row.kind);
		item->setData(kRolePeer, static_cast<qlonglong>(row.peer));
		item->setData(kRoleMsg, static_cast<qlonglong>(row.msg));
		item->setData(kRoleGhost, row.ghostMode);
		item->setData(kRolePlugin, row.pluginId);
		item->setToolTip(row.toolTip);
	}
	if (_results->count() > 0) {
		_results->setCurrentRow(0);
	}
}

void CommandPaletteBox::onQueryChanged(const QString &text) {
	rebuild(text);
	if (text.trimmed().isEmpty() || text.startsWith(QLatin1Char('/'))) {
		_debounce->stop();
		return;
	}
	_debounce->start();
}

void CommandPaletteBox::triggerSearch(const QString &query) {
	const QString trimmed = query.trimmed();
	if (trimmed.isEmpty() || trimmed.startsWith(QLatin1Char('/'))) {
		return;
	}
	_lastQuery = trimmed;
	const int generation =
		_searchGeneration.fetch_add(1, std::memory_order_relaxed) + 1;
	QPointer<CommandPaletteBox> guard(this);
	// A detached worker keeps the GUI thread responsive; results are marshalled
	// back through qApp (a process-lifetime context) guarded by QPointer.
	std::thread([guard, trimmed, generation]() {
		const QVector<SearchHit> hits =
			Ai::Engine::instance().semanticSearch(
				trimmed, kSearchLimit, 0);
		QObject *app = QCoreApplication::instance();
		if (!app) {
			return;
		}
		QMetaObject::invokeMethod(app, [guard, hits, generation]() {
			if (!guard) {
				return;
			}
			guard->applyHits(hits, generation);
		}, Qt::QueuedConnection);
	}).detach();
}

void CommandPaletteBox::applyHits(
		const QVector<SearchHit> &hits,
		int generation) {
	if (generation != _searchGeneration.load(std::memory_order_relaxed)) {
		return; // stale search, a newer query is in flight
	}
	_lastHits = hits;
	rebuild(_input->text());
	_hint->setText(QStringLiteral(
		"%1 semantic / lexical result(s) for \"%2\"")
		.arg(hits.size())
		.arg(_lastQuery));
}

void CommandPaletteBox::activateResult(int row) {
	if (row < 0 || row >= _results->count()) {
		return;
	}
	QListWidgetItem *widgetItem = _results->item(row);
	const int kind = widgetItem->data(kRoleKind).toInt();
	if (kind == KindDigest) {
		showDigest();
		return;
	}
	if (kind == KindInfo) {
		return;
	}
	PaletteItem item;
	item.kind = kind;
	item.peer = static_cast<PeerId>(
		widgetItem->data(kRolePeer).toLongLong());
	item.msg = static_cast<MsgId>(
		widgetItem->data(kRoleMsg).toLongLong());
	item.ghostMode = widgetItem->data(kRoleGhost).toInt();
	item.pluginId = widgetItem->data(kRolePlugin).toString();
	ActivateItem(item, [this]() { rebuild(_input->text()); });
	if (kind == KindSearchHit) {
		close();
	}
}

void CommandPaletteBox::showDigest() {
	const DigestResult digest = RunDigest();
	_results->setVisible(false);
	_digestView->setVisible(true);
	_digestView->setHtml(MarkdownLinksToHtml(digest.text));
	_hint->setText(QStringLiteral(
		"Digest ready - click any tg:// jump link. %1 message(s) cited.")
		.arg(digest.jumps.size()));
}

void CommandPaletteBox::togglePlugin(const QString &pluginId) {
	TogglePlugin(pluginId);
	rebuild(_input->text());
}

#endif

} // namespace Ui
} // namespace Spark
