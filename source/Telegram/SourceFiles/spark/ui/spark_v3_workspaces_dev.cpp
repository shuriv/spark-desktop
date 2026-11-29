// Spark Desktop 3.0 - Spark Workspaces (#7), Visual Hotkey Remapper (#8),
// Custom VIP/Radar Sounds & Focus Mode Timer (#10),
// Plugin Dev Console + Hot-Reload (#11), and Spark Setup Wizard (#12).
#include "spark/ui/spark_v3_workspaces_dev.h"

#if defined(SPARK_DESKTOP_BUILD)

#include "spark/features/ghost_mode_controller.h"
#include "spark/features/spark_local_premium.h"
#include "spark/features/spark_media_radar.h"
#include "spark/features/spark_nextgen.h"
#include "spark/features/spark_power_tools.h"
#include "spark/plugins/spark_plugin_engine.h"
#include "spark/spark_i18n.h"
#include "spark/spark_settings.h"
#include "spark/ui/command_palette_box.h"
#include "spark/ui/plugin_settings_box.h"
#include "spark/ui/spark_theme_studio.h"

#include "base/timer.h"
#include "base/unixtime.h"
#include "base/weak_ptr.h"
#include "core/application.h"
#include "core/file_utilities.h"
#include "data/data_peer.h"
#include "data/data_session.h"
#include "data/data_user.h"
#include "main/main_account.h"
#include "main/main_domain.h"
#include "main/main_session.h"
#include "settings/settings_common.h"
#include "ui/layers/generic_box.h"
#include "ui/painter.h"
#include "ui/rp_widget.h"
#include "ui/toast/toast.h"
#include "ui/vertical_list.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/checkbox.h"
#include "ui/widgets/discrete_sliders.h"
#include "ui/widgets/fields/input_field.h"
#include "spark/ui/spark_ui_helpers.h"
#include "ui/widgets/labels.h"
#include "ui/wrap/slide_wrap.h"
#include "ui/wrap/vertical_layout.h"
#include "window/window_controller.h"
#include "window/window_session_controller.h"
#include "styles/style_boxes.h"
#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "styles/style_settings.h"
#include "styles/style_widgets.h"

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <mmsystem.h>
#ifdef small
#undef small
#endif
#endif // Q_OS_WIN

#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QFileSystemWatcher>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QPointer>
#include <QtCore/QSettings>
#include <QtCore/QUrl>
#include <QtGui/QClipboard>
#include <QtGui/QDesktopServices>
#include <QtGui/QGuiApplication>
#include <QtGui/QKeyEvent>
#include <QtGui/QKeySequence>
#include <QtGui/QPainter>
#include <QtWidgets/QTextEdit>

#include <rpl/rpl.h>

#include <algorithm>
#include <memory>
#include <mutex>
#include <set>
#include <vector>

namespace Spark::Ui {
namespace {

// ---------------------------------------------------------------------------
// #7 Workspaces persistence
// ---------------------------------------------------------------------------
struct WorkspaceProfile {
	QString name;
	AccountId accountId = 0;
	bool ghostEnabled = false;
	quint32 ghostMask = kAllGhostSubModes;
	bool streamerMode = false;
	bool selectiveBlur = false;
	bool customColors = false;
	QString accentHex;
	QString sidebarHex;
	bool wallpaperEnabled = false;
	QString wallpaperPath;
	int sidebarGlass = 82;
	QStringList enabledPlugins;
	bool builtIn = false;
};

[[nodiscard]] QVector<WorkspaceProfile> LoadWorkspaces() {
	QVector<WorkspaceProfile> list;
	// Built-in templates
	list.push_back(WorkspaceProfile{
		.name = Spark::Tr("Work Focus", "Рабочий фокус", "Arbeitsfokus"),
		.ghostEnabled = false,
		.streamerMode = false,
		.selectiveBlur = false,
		.customColors = true,
		.accentHex = QStringLiteral("#3B82F6"),
		.sidebarHex = QStringLiteral("#111827"),
		.wallpaperEnabled = false,
		.sidebarGlass = 90,
		.builtIn = true,
	});
	list.push_back(WorkspaceProfile{
		.name = Spark::Tr("Stream Safe", "Стрим-режим", "Stream-Sicher"),
		.ghostEnabled = true,
		.ghostMask = kAllGhostSubModes,
		.streamerMode = false,
		.selectiveBlur = true,
		.customColors = true,
		.accentHex = QStringLiteral("#A855F7"),
		.sidebarHex = QStringLiteral("#0F0A1E"),
		.wallpaperEnabled = false,
		.sidebarGlass = 92,
		.builtIn = true,
	});
	list.push_back(WorkspaceProfile{
		.name = Spark::Tr("Stealth Night Owl", "Ночной призрак", "Nachteule Stealth"),
		.ghostEnabled = true,
		.ghostMask = kAllGhostSubModes,
		.streamerMode = false,
		.selectiveBlur = false,
		.customColors = true,
		.accentHex = QStringLiteral("#10B981"),
		.sidebarHex = QStringLiteral("#090D16"),
		.wallpaperEnabled = false,
		.sidebarGlass = 80,
		.builtIn = true,
	});

	QSettings s;
	const auto raw = s.value(QStringLiteral("Spark/WorkspacesV3Json")).toByteArray();
	if (!raw.isEmpty()) {
		const auto doc = QJsonDocument::fromJson(raw);
		if (doc.isArray()) {
			for (const auto &v : doc.array()) {
				const auto obj = v.toObject();
				const auto name = obj.value(QStringLiteral("name")).toString().trimmed();
				if (name.isEmpty()) {
					continue;
				}
				WorkspaceProfile p;
				p.name = name;
				p.accountId = static_cast<AccountId>(obj.value(QStringLiteral("accountId")).toInteger(0));
				p.ghostEnabled = obj.value(QStringLiteral("ghostEnabled")).toBool(false);
				p.ghostMask = static_cast<quint32>(obj.value(QStringLiteral("ghostMask")).toInt(int(kAllGhostSubModes)));
				p.streamerMode = obj.value(QStringLiteral("streamerMode")).toBool(false);
				p.selectiveBlur = obj.value(QStringLiteral("selectiveBlur")).toBool(false);
				p.customColors = obj.value(QStringLiteral("customColors")).toBool(false);
				p.accentHex = obj.value(QStringLiteral("accentHex")).toString();
				p.sidebarHex = obj.value(QStringLiteral("sidebarHex")).toString();
				p.wallpaperEnabled = obj.value(QStringLiteral("wallpaperEnabled")).toBool(false);
				p.wallpaperPath = obj.value(QStringLiteral("wallpaperPath")).toString();
				p.sidebarGlass = obj.value(QStringLiteral("sidebarGlass")).toInt(82);
				for (const auto &pv : obj.value(QStringLiteral("enabledPlugins")).toArray()) {
					p.enabledPlugins.push_back(pv.toString());
				}
				p.builtIn = false;
				list.push_back(std::move(p));
			}
		}
	}
	return list;
}

void SaveCustomWorkspaces(const QVector<WorkspaceProfile> &all) {
	QJsonArray arr;
	for (const auto &p : all) {
		if (p.builtIn) {
			continue;
		}
		QJsonObject obj;
		obj.insert(QStringLiteral("name"), p.name);
		obj.insert(QStringLiteral("accountId"), static_cast<qint64>(p.accountId));
		obj.insert(QStringLiteral("ghostEnabled"), p.ghostEnabled);
		obj.insert(QStringLiteral("ghostMask"), int(p.ghostMask));
		obj.insert(QStringLiteral("streamerMode"), p.streamerMode);
		obj.insert(QStringLiteral("selectiveBlur"), p.selectiveBlur);
		obj.insert(QStringLiteral("customColors"), p.customColors);
		obj.insert(QStringLiteral("accentHex"), p.accentHex);
		obj.insert(QStringLiteral("sidebarHex"), p.sidebarHex);
		obj.insert(QStringLiteral("wallpaperEnabled"), p.wallpaperEnabled);
		obj.insert(QStringLiteral("wallpaperPath"), p.wallpaperPath);
		obj.insert(QStringLiteral("sidebarGlass"), p.sidebarGlass);
		QJsonArray pl;
		for (const auto &id : p.enabledPlugins) {
			pl.append(id);
		}
		obj.insert(QStringLiteral("enabledPlugins"), pl);
		arr.append(obj);
	}
	QSettings s;
	s.setValue(
		QStringLiteral("Spark/WorkspacesV3Json"),
		QJsonDocument(arr).toJson(QJsonDocument::Compact));
}

void ApplyWorkspaceProfile(
		Window::SessionController *controller,
		const WorkspaceProfile &p) {
	// 1. Account switch if requested & available
	if (p.accountId != 0 && Core::IsAppLaunched()) {
		auto &domain = Core::App().domain();
		for (const auto &[idx, account] : domain.accounts()) {
			if (account && account->sessionExists()
				&& static_cast<AccountId>(account->session().userId().bare) == p.accountId) {
				if (&domain.active() != account.get()) {
					domain.activate(account.get());
				}
				break;
			}
		}
	}
	// 2. Privacy & Streamer
	SparkSettings::setGhostSubModes(p.ghostEnabled ? (p.ghostMask ? p.ghostMask : kAllGhostSubModes) : 0);
	SparkSettings::setStreamerMode(p.streamerMode);
	NextGen::setSelectiveStreamerBlur(p.selectiveBlur);

	// 3. Theme & Wallpaper Studio
	ThemeStudio::setCustomColorsEnabled(p.customColors);
	if (!p.accentHex.isEmpty() && QColor::isValidColorName(p.accentHex)) {
		ThemeStudio::setElementColor(UiElementColorRole::AccentColor, QColor(p.accentHex));
	}
	if (!p.sidebarHex.isEmpty() && QColor::isValidColorName(p.sidebarHex)) {
		ThemeStudio::setElementColor(UiElementColorRole::SidebarBg, QColor(p.sidebarHex));
	}
	ThemeStudio::setSidebarGlassOpacityPercent(p.sidebarGlass);
	ThemeStudio::setWallpaperEnabled(p.wallpaperEnabled);
	if (!p.wallpaperPath.isEmpty()) {
		ThemeStudio::setWallpaperPath(p.wallpaperPath);
	}
	ThemeStudio::applyPaletteOverrides(true);

	// 4. Plugins sync if custom workspace specified plugin list
	if (!p.builtIn && controller) {
		const auto acctId = static_cast<AccountId>(controller->session().userId().bare);
		auto &engine = Plugins::PythonEngine::instance();
		const auto loaded = engine.loadedPlugins(acctId);
		QSet<QString> want(p.enabledPlugins.begin(), p.enabledPlugins.end());
		for (const auto &meta : loaded) {
			if (!want.contains(meta.id)) {
				engine.requestUnload(meta.id, acctId);
			}
		}
		const auto discovered = engine.discoverPlugins();
		for (const auto &meta : discovered) {
			if (want.contains(meta.id) && !engine.isPluginLoaded(acctId, meta.id)) {
				engine.requestLoad(meta, acctId, {});
			}
		}
	}

	if (controller) {
		controller->showToast(Spark::Tr(
			"Workspace applied: %1",
			"Рабочее пространство применено: %1",
			"Arbeitsbereich angewendet: %1").arg(p.name));
	}
}

// ---------------------------------------------------------------------------
// #8 Key Capture Widget for Hotkey Remapper
// ---------------------------------------------------------------------------
class KeyCaptureWidget final : public ::Ui::RpWidget {
public:
	KeyCaptureWidget(QWidget *parent, QString currentSeq, Fn<void(QString)> onCaptured)
	: ::Ui::RpWidget(parent)
	, _current(std::move(currentSeq))
	, _onCaptured(std::move(onCaptured)) {
		setFocusPolicy(Qt::StrongFocus);
		setMinimumHeight(54);
		setMaximumHeight(54);
	}

protected:
	void paintEvent(QPaintEvent *) override {
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing, true);
		p.setPen(QPen(st::windowActiveTextFg, 2));
		p.setBrush(st::windowBgOver);
		p.drawRoundedRect(rect().adjusted(2, 2, -2, -2), 10, 10);
		p.setPen(st::windowBoldFg);
		p.setFont(st::semiboldFont);
		const auto label = _current.isEmpty()
			? Spark::Tr(
				"Press any key combination now…",
				"Нажмите нужную комбинацию клавиш…",
				"Gewünschte Tastenkombination drücken…")
			: _current;
		p.drawText(rect(), Qt::AlignCenter, label);
	}

	void keyPressEvent(QKeyEvent *e) override {
		const int key = e->key();
		if (key == Qt::Key_unknown
			|| key == Qt::Key_Control
			|| key == Qt::Key_Shift
			|| key == Qt::Key_Alt
			|| key == Qt::Key_Meta) {
			return;
		}
		if (key == Qt::Key_Escape) {
			return;
		}
		const auto mods = e->modifiers() & (
			Qt::ControlModifier | Qt::ShiftModifier | Qt::AltModifier | Qt::MetaModifier);
		const QKeySequence seq(int(mods) | key);
		_current = seq.toString(QKeySequence::PortableText);
		update();
		if (_onCaptured) {
			_onCaptured(_current);
		}
		e->accept();
	}

private:
	QString _current;
	Fn<void(QString)> _onCaptured;
};

[[nodiscard]] QString CheckTelegramHotkeyConflict(const QString &portableSeq) {
	static const std::pair<const char *, const char *> kKnownUpstream[] = {
		{ "Ctrl+F", "Search in Chat" },
		{ "Ctrl+W", "Close Window / Minimize to Tray" },
		{ "Ctrl+Q", "Quit Telegram" },
		{ "Ctrl+Shift+T", "Reopen Closed Window" },
		{ "Ctrl+M", "Minimize Window" },
		{ "Ctrl+L", "Lock Telegram" },
		{ "Ctrl+0", "Saved Messages" },
	};
	for (const auto &[seq, desc] : kKnownUpstream) {
		if (portableSeq.compare(QLatin1String(seq), Qt::CaseInsensitive) == 0) {
			return QString::fromLatin1(desc);
		}
	}
	return QString();
}

// ---------------------------------------------------------------------------
// #10 Focus Mode Timer & Custom Sounds State
// ---------------------------------------------------------------------------
struct FocusState {
	std::mutex mutex;
	qint64 endsAtUnixSec = 0;
	bool allowVipOnly = true;
	rpl::event_stream<> changed;
};

FocusState &Focus() {
	static FocusState s;
	return s;
}

// ---------------------------------------------------------------------------
// #11 Plugin Hot-Reload Watcher
// ---------------------------------------------------------------------------
struct HotReloadController : public QObject {
	QFileSystemWatcher watcher;
	base::Timer debounceTimer;
	QSet<QString> pendingFiles;
	bool enabled = false;

	HotReloadController()
	: debounceTimer([this] { flushReloads(); }) {
		QSettings s;
		enabled = s.value(QStringLiteral("Spark/PluginHotReload"), false).toBool();
		QObject::connect(&watcher, &QFileSystemWatcher::fileChanged, this, [this](const QString &path) {
			if (!enabled) {
				return;
			}
			// Re-add watched path if editors replaced it atomically
			if (QFileInfo::exists(path) && !watcher.files().contains(path)) {
				watcher.addPath(path);
			}
			pendingFiles.insert(path);
			debounceTimer.callOnce(350);
		});
		QObject::connect(&watcher, &QFileSystemWatcher::directoryChanged, this, [this](const QString &) {
			if (enabled) {
				syncWatchedPaths();
			}
		});
		if (enabled) {
			syncWatchedPaths();
		}
	}

	void syncWatchedPaths() {
		if (!watcher.files().isEmpty()) {
			watcher.removePaths(watcher.files());
		}
		if (!watcher.directories().isEmpty()) {
			watcher.removePaths(watcher.directories());
		}
		if (!enabled) {
			return;
		}
		const auto dirPath = SparkSettings::pluginsDir();
		QDir().mkpath(dirPath);
		watcher.addPath(dirPath);
		const QDir dir(dirPath);
		const auto entries = dir.entryInfoList(
			{ QStringLiteral("*.plugin"), QStringLiteral("*.py"), QStringLiteral("*.elyx"), QStringLiteral("*.eaf") },
			QDir::Files | QDir::Readable);
		for (const auto &fi : entries) {
			watcher.addPath(fi.absoluteFilePath());
		}
	}

	void flushReloads() {
		if (!enabled || pendingFiles.isEmpty()) {
			pendingFiles.clear();
			return;
		}
		const auto files = pendingFiles;
		pendingFiles.clear();
		auto &engine = Plugins::PythonEngine::instance();
		if (!engine.running()) {
			return;
		}
		AccountId acctId = 0;
		if (Core::IsAppLaunched()) {
			if (const auto *active = Core::App().activeAccount().maybeSession()) {
				acctId = static_cast<AccountId>(active->userId().bare);
			}
		}
		for (const auto &path : files) {
			if (!QFileInfo::exists(path)) {
				continue;
			}
			const auto meta = engine.classify(path);
			if (!meta.id.isEmpty() && meta.enabled()) {
				engine.appendLog(
					meta.id,
					QStringLiteral("[Hot-Reload] Detected file save -> reloading %1")
						.arg(QFileInfo(path).fileName()));
				engine.requestReload(meta, acctId, {});
			}
		}
	}
};

HotReloadController &HotReloader() {
	static HotReloadController instance;
	return instance;
}

} // namespace

// ---------------------------------------------------------------------------
// #7 Spark Workspaces UI
// ---------------------------------------------------------------------------
void ShowWorkspacesBox(Window::SessionController *controller) {
	if (!controller) {
		return;
	}
	const auto weakCtrl = base::make_weak(controller);

	auto box = Box([=](not_null<::Ui::GenericBox*> box) {
		box->setWidth(st::boxWideWidth);
		box->setTitle(Spark::TrValue(
			"Spark Workspaces",
			"Рабочие пространства Spark",
			"Spark-Arbeitsbereiche"));

		const auto layout = box->verticalLayout();
		box->addRow(
			object_ptr<::Ui::FlatLabel>(
				box,
				Spark::TrValue(
					"1-click profile switcher combining account, theme/wallpaper, Ghost Mode, Streamer Blur, and enabled plugins.",
					"Переключение профилей в 1 клик: аккаунт, тема/обои, режим призрака, размытие стримера и плагины.",
					"1-Klick-Profilwechsel für Konto, Design/Hintergrund, Geistmodus, Streamer-Unschärfe und Plugins."),
				st::boxDividerLabel),
			st::boxRowPadding);

		const auto nameInput = box->addRow(
			object_ptr<::Ui::InputField>(
				box,
				Spark::Ui::RoundedInputFieldStyle(),
				Spark::TrValue(
					"New workspace name (e.g. Coding, Crypto, Gaming)…",
					"Имя нового профиля (напр. Работа, Стрим, Игры)…",
					"Name für neuen Arbeitsbereich…"),
				QString()),
			st::boxRowPadding);

		const auto listWrap = layout->add(object_ptr<::Ui::VerticalLayout>(layout));

		const auto rebuild = std::make_shared<Fn<void()>>();
		*rebuild = [boxWeak = base::make_weak(box.get()), weakCtrl, listWrap, rebuild] {
			const auto b = boxWeak.get();
			if (!b) {
				return;
			}
			while (listWrap->count() > 0) {
				delete listWrap->widgetAt(0);
			}
			const auto profiles = LoadWorkspaces();
			for (const auto &p : profiles) {
				QString desc;
				desc += p.ghostEnabled ? QStringLiteral("👻 Ghost ON · ") : QStringLiteral("Ghost OFF · ");
				desc += p.selectiveBlur ? QStringLiteral("🎥 Blur ON · ") : QStringLiteral("Blur OFF · ");
				desc += p.customColors ? QStringLiteral("🎨 Custom Theme") : QStringLiteral("Default Theme");
				if (!p.enabledPlugins.isEmpty()) {
					desc += QStringLiteral(" · %1 plugins").arg(p.enabledPlugins.size());
				}

				const auto applyBtn = ::Settings::AddButtonWithIcon(
					listWrap,
					rpl::single((p.builtIn ? QStringLiteral("★ ") : QStringLiteral("● ")) + p.name),
					st::settingsButton,
					{ &st::menuIconCustomize });
				applyBtn->setClickedCallback([boxWeak, weakCtrl, p] {
					ApplyWorkspaceProfile(weakCtrl.get(), p);
					if (const auto sb = boxWeak.get()) {
						sb->closeBox();
					}
				});

				listWrap->add(
					object_ptr<::Ui::FlatLabel>(listWrap, rpl::single(desc), st::boxDividerLabel),
					st::boxRowPadding);

				if (!p.builtIn) {
					const auto delBtn = ::Settings::AddButtonWithIcon(
						listWrap,
						Spark::TrValue("Delete Workspace", "Удалить профиль", "Arbeitsbereich löschen"),
						st::settingsButtonLight,
						{ &st::menuIconDelete });
					const auto targetName = p.name;
					delBtn->setClickedCallback([targetName, rebuild] {
						auto current = LoadWorkspaces();
						current.erase(
							std::remove_if(current.begin(), current.end(), [&](const WorkspaceProfile &w) {
								return !w.builtIn && w.name == targetName;
							}),
							current.end());
						SaveCustomWorkspaces(current);
						(*rebuild)();
					});
				}
				::Ui::AddDivider(listWrap);
			}
			if (b->width() > 0) {
				listWrap->resizeToWidth(b->width());
			}
		};

		const auto saveBtn = ::Settings::AddButtonWithIcon(
			layout,
			Spark::TrValue(
				"Save Current Setup as Workspace",
				"Сохранить текущие настройки как профиль",
				"Aktuelle Einstellungen als Arbeitsbereich speichern"),
			st::settingsButton,
			{ &st::menuIconAddAccount });
		saveBtn->setClickedCallback([boxWeak = base::make_weak(box.get()), weakCtrl, nameInput, rebuild] {
			const auto name = nameInput->getLastText().trimmed();
			const auto ctrl = weakCtrl.get();
			if (name.isEmpty()) {
				if (const auto b = boxWeak.get()) {
					b->showToast(Spark::Tr(
						"Enter a workspace name first.",
						"Сначала введите название профиля.",
						"Bitte zuerst einen Namen eingeben."));
				}
				return;
			}
			WorkspaceProfile p;
			p.name = name;
			p.accountId = ctrl ? static_cast<AccountId>(ctrl->session().userId().bare) : 0;
			p.ghostEnabled = (SparkSettings::ghostSubModes() != 0);
			p.ghostMask = SparkSettings::ghostSubModes();
			p.streamerMode = SparkSettings::streamerMode();
			p.selectiveBlur = NextGen::selectiveStreamerBlur();
			p.customColors = ThemeStudio::customColorsEnabled();
			if (const auto c = ThemeStudio::elementColor(UiElementColorRole::AccentColor)) {
				p.accentHex = c->name();
			}
			if (const auto c = ThemeStudio::elementColor(UiElementColorRole::SidebarBg)) {
				p.sidebarHex = c->name();
			}
			p.wallpaperEnabled = ThemeStudio::wallpaperEnabled();
			p.wallpaperPath = ThemeStudio::wallpaperPath();
			p.sidebarGlass = ThemeStudio::sidebarGlassOpacityPercent();
			if (p.accountId != 0) {
				for (const auto &meta : Plugins::PythonEngine::instance().loadedPlugins(p.accountId)) {
					p.enabledPlugins.push_back(meta.id);
				}
			}
			p.builtIn = false;

			auto all = LoadWorkspaces();
			all.erase(
				std::remove_if(all.begin(), all.end(), [&](const WorkspaceProfile &w) {
					return !w.builtIn && w.name.compare(name, Qt::CaseInsensitive) == 0;
				}),
				all.end());
			all.push_back(std::move(p));
			SaveCustomWorkspaces(all);
			nameInput->clear();
			(*rebuild)();
			if (const auto b = boxWeak.get()) {
				b->showToast(Spark::Tr(
					"Workspace \"%1\" saved!",
					"Профиль «%1» сохранён!",
					"Arbeitsbereich „%1“ gespeichert!").arg(name));
			}
		});

		::Ui::AddSkip(layout);
		(*rebuild)();

		box->addButton(
			Spark::TrValue("Close", "Закрыть", "Schließen"),
			[box] { box->closeBox(); });
	});

	controller->show(std::move(box), ::Ui::LayerOption::KeepOther);
}

// ---------------------------------------------------------------------------
// #8 Visual Hotkey Remapper
// ---------------------------------------------------------------------------
QVector<SparkHotkeyEntry> SparkHotkeyCatalog() {
	return {
		{ QStringLiteral("command_palette"), QStringLiteral("Ctrl+K"),
			QStringLiteral("Command Palette & Search"),
			QStringLiteral("Палитра команд и поиск"),
			QStringLiteral("Befehlspalette & Suche") },
		{ QStringLiteral("streamer_panic"), QStringLiteral("Ctrl+Shift+H"),
			QStringLiteral("Streamer Panic / Blur Toggle"),
			QStringLiteral("Режим стримера / размытие"),
			QStringLiteral("Streamer-Panik / Unschärfe") },
		{ QStringLiteral("floating_scratchpad"), QStringLiteral("Ctrl+Shift+N"),
			QStringLiteral("Floating Scratchpad"),
			QStringLiteral("Плавающий блокнот"),
			QStringLiteral("Schwebender Notizblock") },
		{ QStringLiteral("screen_ocr"), QStringLiteral("Ctrl+Shift+O"),
			QStringLiteral("Screen Region OCR & Translator"),
			QStringLiteral("OCR области экрана и перевод"),
			QStringLiteral("Bildschirm-OCR & Übersetzer") },
		{ QStringLiteral("translate_draft"), QStringLiteral("Ctrl+Alt+T"),
			QStringLiteral("Translate Composer Draft (AI)"),
			QStringLiteral("Перевести черновик (ИИ)"),
			QStringLiteral("Entwurf übersetzen (KI)") },
		{ QStringLiteral("rewrite_draft"), QStringLiteral("Ctrl+Shift+R"),
			QStringLiteral("Rewrite Composer Draft (AI)"),
			QStringLiteral("Переписать черновик (ИИ)"),
			QStringLiteral("Entwurf umschreiben (KI)") },
		{ QStringLiteral("toggle_ghost"), QStringLiteral("Ctrl+Shift+G"),
			QStringLiteral("Quick Toggle Ghost Mode"),
			QStringLiteral("Быстрый режим призрака"),
			QStringLiteral("Geistmodus umschalten") },
		{ QStringLiteral("wasapi_record"), QStringLiteral("Ctrl+Shift+W"),
			QStringLiteral("Record PC System Audio (WASAPI)"),
			QStringLiteral("Запись звука ПК (WASAPI)"),
			QStringLiteral("PC-Systemaudio aufnehmen") },
	};
}

void ShowHotkeyRemapperBox(Window::SessionController *controller) {
	if (!controller) {
		return;
	}
	const auto weakCtrl = base::make_weak(controller);

	auto box = Box([=](not_null<::Ui::GenericBox*> box) {
		box->setWidth(st::boxWideWidth);
		box->setTitle(Spark::TrValue(
			"Visual Hotkey Remapper",
			"Настройка горячих клавиш",
			"Tastenkürzel anpassen"));

		const auto layout = box->verticalLayout();
		box->addRow(
			object_ptr<::Ui::FlatLabel>(
				box,
				Spark::TrValue(
					"Click any Spark action below to record a new keyboard shortcut. Changes apply live immediately.",
					"Нажмите на любое действие Spark ниже, чтобы назначить новую комбинацию. Изменения применяются сразу.",
					"Klicke auf eine Aktion, um ein neues Tastenkürzel aufzunehmen. Änderungen gelten sofort."),
				st::boxDividerLabel),
			st::boxRowPadding);

		const auto listWrap = layout->add(object_ptr<::Ui::VerticalLayout>(layout));

		const auto rebuild = std::make_shared<Fn<void()>>();
		*rebuild = [boxWeak = base::make_weak(box.get()), weakCtrl, listWrap, rebuild] {
			const auto b = boxWeak.get();
			if (!b) {
				return;
			}
			while (listWrap->count() > 0) {
				delete listWrap->widgetAt(0);
			}
			const auto catalog = SparkHotkeyCatalog();
			for (const auto &entry : catalog) {
				const auto currentSeq = NextGen::customHotkey(entry.actionId, entry.defaultKey);
				const auto label = Spark::Tr(
					entry.labelEn.toUtf8().constData(),
					entry.labelRu.toUtf8().constData(),
					entry.labelDe.toUtf8().constData());
				const auto btn = ::Settings::AddButtonWithIcon(
					listWrap,
					rpl::single(label + QStringLiteral("  [") + currentSeq + QLatin1Char(']')),
					st::settingsButton,
					{ &st::menuIconCustomize });
				btn->setClickedCallback([weakCtrl, entry, currentSeq, rebuild] {
					const auto ctrl = weakCtrl.get();
					if (!ctrl) {
						return;
					}
					ctrl->show(Box([=](not_null<::Ui::GenericBox*> capBox) {
						auto captured = std::make_shared<QString>(currentSeq);
						capBox->setTitle(rpl::single(Spark::Tr(
							entry.labelEn.toUtf8().constData(),
							entry.labelRu.toUtf8().constData(),
							entry.labelDe.toUtf8().constData())));
						const auto warnLbl = capBox->addRow(
							object_ptr<::Ui::FlatLabel>(capBox, QString(), st::boxDividerLabel),
							st::boxRowPadding);
						const auto capWidget = capBox->addRow(
							object_ptr<KeyCaptureWidget>(
								capBox,
								currentSeq,
								[captured, warnLbl, entry](QString seq) {
									*captured = seq;
									QStringList warnings;
									if (const auto up = CheckTelegramHotkeyConflict(seq); !up.isEmpty()) {
										warnings.push_back(Spark::Tr(
											"⚠ Conflicts with Telegram: %1",
											"⚠ Конфликт с Telegram: %1",
											"⚠ Konflikt mit Telegram: %1").arg(up));
									}
									for (const auto &other : SparkHotkeyCatalog()) {
										if (other.actionId != entry.actionId
											&& NextGen::customHotkey(other.actionId, other.defaultKey)
												.compare(seq, Qt::CaseInsensitive) == 0) {
											warnings.push_back(Spark::Tr(
												"⚠ Already used by Spark: %1",
												"⚠ Уже занято в Spark: %1",
												"⚠ Bereits verwendet von Spark: %1").arg(other.labelEn));
										}
									}
									warnLbl->setText(warnings.join(QLatin1Char('\n')));
								}),
							st::boxRowPadding);
						capWidget->setFocus();
						capBox->addButton(
							Spark::TrValue("Save Shortcut", "Сохранить", "Speichern"),
							[capBox, entry, captured, rebuild] {
								if (!captured->trimmed().isEmpty()) {
									NextGen::setCustomHotkey(entry.actionId, *captured);
									RefreshAllSparkHotkeys();
									(*rebuild)();
								}
								capBox->closeBox();
							});
						capBox->addLeftButton(
							Spark::TrValue("Default", "По умолчанию", "Standard"),
							[capBox, entry, rebuild] {
								NextGen::setCustomHotkey(entry.actionId, entry.defaultKey);
								RefreshAllSparkHotkeys();
								(*rebuild)();
								capBox->closeBox();
							});
						capBox->addButton(
							Spark::TrValue("Cancel", "Отмена", "Abbrechen"),
							[capBox] { capBox->closeBox(); });
					}), ::Ui::LayerOption::KeepOther);
				});
			}
			if (b->width() > 0) {
				listWrap->resizeToWidth(b->width());
			}
		};

		(*rebuild)();

		box->addLeftButton(
			Spark::TrValue("Reset All", "Сбросить все", "Alle zurücksetzen"),
			[box, rebuild] {
				NextGen::resetAllCustomHotkeys();
				RefreshAllSparkHotkeys();
				(*rebuild)();
				box->showToast(Spark::Tr(
					"All Spark hotkeys reset to defaults.",
					"Все горячие клавиши Spark сброшены.",
					"Alle Spark-Tastenkürzel zurückgesetzt."));
			});
		box->addButton(
			Spark::TrValue("Close", "Закрыть", "Schließen"),
			[box] { box->closeBox(); });
	});

	controller->show(std::move(box), ::Ui::LayerOption::KeepOther);
}

// ---------------------------------------------------------------------------
// #10 Custom VIP/Radar Sounds & Focus Mode Pomodoro Timer
// ---------------------------------------------------------------------------
bool IsFocusModeActive() {
	auto &f = Focus();
	std::lock_guard<std::mutex> lock(f.mutex);
	return f.endsAtUnixSec > QDateTime::currentSecsSinceEpoch();
}

qint64 FocusModeRemainingSeconds() {
	auto &f = Focus();
	std::lock_guard<std::mutex> lock(f.mutex);
	const qint64 now = QDateTime::currentSecsSinceEpoch();
	return (f.endsAtUnixSec > now) ? (f.endsAtUnixSec - now) : 0;
}

bool ShouldSuppressNotificationInFocusMode(AccountId accountId, PeerId peerId) {
	bool active = false;
	bool allowVip = true;
	{
		auto &f = Focus();
		std::lock_guard<std::mutex> lock(f.mutex);
		active = f.endsAtUnixSec > QDateTime::currentSecsSinceEpoch();
		allowVip = f.allowVipOnly;
	}
	if (!active) {
		return false;
	}
	if (allowVip) {
		// VIP = has custom sound OR has a CRM tag!
		if (!CustomPeerSoundPath(accountId, peerId).isEmpty()) {
			return false;
		}
		if (!NextGen::peerCrmTag(accountId, peerId).label.isEmpty()) {
			return false;
		}
	}
	return true;
}

QString CustomPeerSoundPath(AccountId accountId, PeerId peerId) {
	if (accountId == 0 || peerId == 0) {
		return QString();
	}
	QSettings s;
	return s.value(QStringLiteral("Spark/CustomSounds/%1_%2")
		.arg(accountId)
		.arg(peerId)).toString();
}

void SetCustomPeerSoundPath(
		AccountId accountId,
		PeerId peerId,
		const QString &filePath) {
	if (accountId == 0 || peerId == 0) {
		return;
	}
	QSettings s;
	const auto key = QStringLiteral("Spark/CustomSounds/%1_%2")
		.arg(accountId)
		.arg(peerId);
	if (filePath.trimmed().isEmpty()) {
		s.remove(key);
	} else {
		s.setValue(key, filePath.trimmed());
	}
}

QString CustomRadarSoundPath() {
	QSettings s;
	return s.value(QStringLiteral("Spark/CustomSounds/radar_default")).toString();
}

void SetCustomRadarSoundPath(const QString &filePath) {
	QSettings s;
	const auto key = QStringLiteral("Spark/CustomSounds/radar_default");
	if (filePath.trimmed().isEmpty()) {
		s.remove(key);
	} else {
		s.setValue(key, filePath.trimmed());
	}
}

bool PlayCustomSoundFile(const QString &filePath) {
	if (filePath.isEmpty() || !QFileInfo::exists(filePath)) {
		return false;
	}
#ifdef Q_OS_WIN
	const auto lower = filePath.toLower();
	const auto native = QDir::toNativeSeparators(filePath);
	const std::wstring wpath = native.toStdWString();
	if (lower.endsWith(QStringLiteral(".wav"))) {
		return PlaySoundW(wpath.c_str(), nullptr, SND_FILENAME | SND_ASYNC | SND_NODEFAULT) != FALSE;
	}
	// MP3 / M4A / WMA fallback via WinMM MCI
	mciSendStringW(L"close spark_sfx", nullptr, 0, nullptr);
	const std::wstring openCmd = L"open \"" + wpath + L"\" alias spark_sfx";
	if (mciSendStringW(openCmd.c_str(), nullptr, 0, nullptr) == 0) {
		return mciSendStringW(L"play spark_sfx", nullptr, 0, nullptr) == 0;
	}
#endif // Q_OS_WIN
	return false;
}

bool TryPlayCustomSparkSound(AccountId accountId, PeerId peerId) {
	const auto path = CustomPeerSoundPath(accountId, peerId);
	if (path.isEmpty()) {
		return false;
	}
	return PlayCustomSoundFile(path);
}

rpl::producer<> FocusModeChanged() {
	return Focus().changed.events();
}

void ShowSoundsAndFocusBox(
		Window::SessionController *controller,
		PeerData *focusPeer) {
	if (!controller) {
		return;
	}
	const auto accountId = static_cast<AccountId>(controller->session().userId().bare);
	PeerData *targetPeer = focusPeer ? focusPeer : controller->activeChatCurrent().peer();
	const auto peerId = targetPeer ? static_cast<PeerId>(targetPeer->id.value) : PeerId(0);
	const auto peerName = targetPeer ? targetPeer->name() : QString();

	auto box = Box([=](not_null<::Ui::GenericBox*> box) {
		box->setWidth(st::boxWideWidth);
		box->setTitle(Spark::TrValue(
			"Focus Mode & Custom VIP/Radar Sounds",
			"Режим фокуса и кастомные звуки VIP / Радара",
			"Fokusmodus & Eigene VIP-/Radar-Töne"));

		const auto layout = box->verticalLayout();

		::Ui::AddSubsectionTitle(
			layout,
			Spark::TrValue(
				"Focus Mode Pomodoro Timer",
				"Таймер режима фокуса (Pomodoro)",
				"Fokusmodus Pomodoro-Timer"));

		const auto statusText = box->lifetime().make_state<rpl::variable<QString>>();
		const auto refreshStatus = [=] {
			const qint64 rem = FocusModeRemainingSeconds();
			if (rem > 0) {
				const int mins = int(rem / 60);
				const int secs = int(rem % 60);
				*statusText = Spark::Tr(
					"ACTIVE — %1m %2s remaining (non-VIP notifications muted)",
					"АКТИВЕН — осталось %1м %2с (уведомления не-VIP отключены)",
					"AKTIV — noch %1m %2s (Nicht-VIP-Benachrichtigungen stumm)")
					.arg(mins)
					.arg(secs, 2, 10, QLatin1Char('0'));
			} else {
				*statusText = Spark::Tr(
					"Focus Mode is OFF — all chat notifications behave normally.",
					"Режим фокуса ВЫКЛ — все уведомления работают обычно.",
					"Fokusmodus ist AUS — alle Benachrichtigungen sind normal.");
			}
		};
		refreshStatus();

		box->addRow(
			object_ptr<::Ui::FlatLabel>(box, statusText->value(), st::boxLabel),
			st::boxRowPadding);

		const auto ticker = box->lifetime().make_state<base::Timer>([=] {
			refreshStatus();
		});
		ticker->callEach(1000);

		const auto startFocus = [=](int minutes) {
			{
				auto &f = Focus();
				std::lock_guard<std::mutex> lock(f.mutex);
				f.endsAtUnixSec = (minutes > 0)
					? (QDateTime::currentSecsSinceEpoch() + qint64(minutes) * 60LL)
					: 0;
			}
			Focus().changed.fire({});
			refreshStatus();
			box->showToast(minutes > 0
				? Spark::Tr(
					"Focus Mode started for %1 minutes.",
					"Режим фокуса включён на %1 минут.",
					"Fokusmodus für %1 Minuten gestartet.").arg(minutes)
				: Spark::Tr(
					"Focus Mode stopped.",
					"Режим фокуса остановлен.",
					"Fokusmodus gestoppt."));
		};

		::Settings::AddButtonWithIcon(
			layout,
			Spark::TrValue(
				"Start 25-min Focus Pomodoro",
				"Запустить фокус на 25 минут",
				"25-Min.-Fokus-Pomodoro starten"),
			st::settingsButton,
			{ &st::menuIconTimer }
		)->setClickedCallback([=] { startFocus(25); });

		::Settings::AddButtonWithIcon(
			layout,
			Spark::TrValue(
				"Start 50-min Deep Work Session",
				"Запустить глубокий фокус на 50 минут",
				"50-Min.-Deep-Work starten"),
			st::settingsButton,
			{ &st::menuIconTimer }
		)->setClickedCallback([=] { startFocus(50); });

		::Settings::AddButtonWithIcon(
			layout,
			Spark::TrValue(
				"Stop Focus Mode Now",
				"Остановить режим фокуса",
				"Fokusmodus jetzt beenden"),
			st::settingsButtonLight,
			{ &st::menuIconCancel }
		)->setClickedCallback([=] { startFocus(0); });

		const auto vipToggle = ::Settings::AddButtonWithIcon(
			layout,
			Spark::TrValue(
				"Allow VIP & CRM-Tagged Chats Through Focus",
				"Пропускать VIP и чаты с CRM-тегами",
				"VIP- & CRM-markierte Chats durchlassen"),
			st::settingsButtonNoIcon);
		vipToggle->toggleOn(rpl::single(Focus().allowVipOnly));
		vipToggle->toggledChanges() | rpl::on_next([](bool on) {
			auto &f = Focus();
			std::lock_guard<std::mutex> lock(f.mutex);
			f.allowVipOnly = on;
		}, vipToggle->lifetime());

		::Ui::AddSkip(layout);
		::Ui::AddDivider(layout);
		::Ui::AddSkip(layout);
		::Ui::AddSubsectionTitle(
			layout,
			Spark::TrValue(
				"Custom VIP & Radar Notification Sounds (.wav / .mp3)",
				"Кастомные звуки уведомлений VIP и Радара (.wav / .mp3)",
				"Eigene VIP- & Radar-Benachrichtigungstöne (.wav / .mp3)"));

		const auto audioFilter = Spark::Tr(
			"Audio Files (*.wav *.mp3 *.m4a);;",
			"Аудиофайлы (*.wav *.mp3 *.m4a);;",
			"Audiodateien (*.wav *.mp3 *.m4a);;") + FileDialog::AllFilesFilter();

		if (peerId != 0) {
			const auto peerSoundVar = box->lifetime().make_state<rpl::variable<QString>>();
			const auto refreshPeerSound = [=] {
				const auto p = CustomPeerSoundPath(accountId, peerId);
				*peerSoundVar = p.isEmpty()
					? Spark::Tr("Default Telegram sound", "Стандартный звук Telegram", "Standard-Telegram-Ton")
					: QFileInfo(p).fileName();
			};
			refreshPeerSound();

			box->addRow(
				object_ptr<::Ui::FlatLabel>(
					box,
					rpl::single(Spark::Tr(
						"Chat sound (%1):",
						"Звук для чата (%1):",
						"Chat-Ton (%1):").arg(peerName)),
					st::settingsExperimentalTitle),
				st::boxRowPadding);
			box->addRow(
				object_ptr<::Ui::FlatLabel>(box, peerSoundVar->value(), st::boxDividerLabel),
				st::boxRowPadding);

			::Settings::AddButtonWithIcon(
				layout,
				Spark::TrValue("Choose Chat Sound…", "Выбрать звук чата…", "Chat-Ton wählen…"),
				st::settingsButton,
				{ &st::menuIconSoundOn }
			)->setClickedCallback([=] {
				FileDialog::GetOpenPath(
					QPointer<QWidget>(box.get()),
					Spark::Tr("Choose Notification Sound", "Выберите звук уведомления", "Benachrichtigungston wählen"),
					audioFilter,
					[=](FileDialog::OpenResult &&res) {
						if (!res.paths.isEmpty()) {
							SetCustomPeerSoundPath(accountId, peerId, res.paths.front());
							refreshPeerSound();
							(void)PlayCustomSoundFile(res.paths.front());
						}
					});
			});

			::Settings::AddButtonWithIcon(
				layout,
				Spark::TrValue("Test / Clear Chat Sound", "Тест / Сбросить звук чата", "Testen / Chat-Ton löschen"),
				st::settingsButtonLight,
				{ &st::menuIconRestore }
			)->setClickedCallback([=] {
				const auto p = CustomPeerSoundPath(accountId, peerId);
				if (!p.isEmpty()) {
					SetCustomPeerSoundPath(accountId, peerId, QString());
					refreshPeerSound();
					box->showToast(Spark::Tr("Chat sound reset.", "Звук чата сброшен.", "Chat-Ton zurückgesetzt."));
				}
			});
		}

		const auto radarSoundVar = box->lifetime().make_state<rpl::variable<QString>>();
		const auto refreshRadarSound = [=] {
			const auto p = CustomRadarSoundPath();
			*radarSoundVar = p.isEmpty()
				? Spark::Tr("Default Radar sound", "Стандартный звук Радара", "Standard-Radar-Ton")
				: QFileInfo(p).fileName();
		};
		refreshRadarSound();

		box->addRow(
			object_ptr<::Ui::FlatLabel>(
				box,
				Spark::TrValue("Keyword Radar Alert Sound:", "Звук срабатывания Радара:", "Keyword-Radar-Alarmton:"),
				st::settingsExperimentalTitle),
			st::boxRowPadding);
		box->addRow(
			object_ptr<::Ui::FlatLabel>(box, radarSoundVar->value(), st::boxDividerLabel),
			st::boxRowPadding);

		::Settings::AddButtonWithIcon(
			layout,
			Spark::TrValue("Choose Radar Sound…", "Выбрать звук Радара…", "Radar-Ton wählen…"),
			st::settingsButton,
			{ &st::menuIconSoundOn }
		)->setClickedCallback([=] {
			FileDialog::GetOpenPath(
				QPointer<QWidget>(box.get()),
				Spark::Tr("Choose Radar Alert Sound", "Выберите звук Радара", "Radar-Ton wählen"),
				audioFilter,
				[=](FileDialog::OpenResult &&res) {
					if (!res.paths.isEmpty()) {
						SetCustomRadarSoundPath(res.paths.front());
						refreshRadarSound();
						(void)PlayCustomSoundFile(res.paths.front());
					}
				});
		});

		box->addButton(
			Spark::TrValue("Close", "Закрыть", "Schließen"),
			[box] { box->closeBox(); });
	});

	controller->show(std::move(box), ::Ui::LayerOption::KeepOther);
}

// ---------------------------------------------------------------------------
// #11 Plugin Dev Console + Hot-Reload Watcher
// ---------------------------------------------------------------------------
bool IsPluginHotReloadEnabled() {
	return HotReloader().enabled;
}

void SetPluginHotReloadEnabled(bool enabled) {
	auto &hr = HotReloader();
	hr.enabled = enabled;
	QSettings s;
	s.setValue(QStringLiteral("Spark/PluginHotReload"), enabled);
	hr.syncWatchedPaths();
}

void EnsurePluginHotReloadWatcher() {
	auto &hr = HotReloader();
	if (hr.enabled) {
		hr.syncWatchedPaths();
	}
	static rpl::lifetime radarSoundLifetime;
	static bool radarHooked = false;
	if (!radarHooked) {
		radarHooked = true;
		MediaRadar::radarHitRecorded(
		) | rpl::on_next([](const RadarHit &) {
			const auto path = CustomRadarSoundPath();
			if (!path.isEmpty()) {
				(void)PlayCustomSoundFile(path);
			}
		}, radarSoundLifetime);
	}
}

void ShowPluginDevConsoleBox(Window::SessionController *controller) {
	if (!controller || SparkSettings::streamerMode()) {
		return;
	}
	const auto accountId = static_cast<AccountId>(controller->session().userId().bare);

	auto box = Box([=](not_null<::Ui::GenericBox*> box) {
		box->setWidth(st::boxWideWidth);
		box->setTitle(Spark::TrValue(
			"Plugin Dev Console & Hot-Reload",
			"Консоль разработчика плагинов и Hot-Reload",
			"Plugin-Entwicklerkonsole & Hot-Reload"));

		const auto layout = box->verticalLayout();

		const auto hotToggle = ::Settings::AddButtonWithIcon(
			layout,
			Spark::TrValue(
				"Auto Hot-Reload Plugins on File Save",
				"Авто-перезагрузка плагинов при сохранении файла",
				"Plugins beim Speichern automatisch neu laden"),
			st::settingsButtonNoIcon);
		hotToggle->toggleOn(rpl::single(IsPluginHotReloadEnabled()));
		hotToggle->toggledChanges() | rpl::on_next([](bool on) {
			SetPluginHotReloadEnabled(on);
		}, hotToggle->lifetime());

		const auto filterInput = box->addRow(
			object_ptr<::Ui::InputField>(
				box,
				Spark::Ui::RoundedInputFieldStyle(),
				Spark::TrValue("Filter logs by plugin ID or keyword…", "Фильтр логов по ID плагина или слову…", "Logs filtern…"),
				QString()),
			st::boxRowPadding);

		const auto logField = box->addRow(
			object_ptr<::Ui::InputField>(
				box,
				Spark::Ui::RoundedInputFieldStyle(),
				::Ui::InputField::Mode::MultiLine,
				Spark::TrValue("Live plugin stdout / stderr / tracebacks…", "Логи stdout / stderr / traceback плагинов…", "Live-Plugin-Ausgaben & Tracebacks…"),
				QString()),
			st::boxRowPadding);
		logField->rawTextEdit()->setReadOnly(true);
		logField->setMinHeight(230);
		logField->setMaxHeight(380);

		const auto refreshLogs = [=] {
			auto &engine = Plugins::PythonEngine::instance();
			const auto filter = filterInput->getLastText().trimmed();
			QStringList merged;
			const auto discovered = engine.discoverPlugins();
			for (const auto &meta : discovered) {
				const auto log = engine.consoleLog(meta.id).trimmed();
				if (log.isEmpty()) {
					continue;
				}
				if (!filter.isEmpty()
					&& !meta.id.contains(filter, Qt::CaseInsensitive)
					&& !log.contains(filter, Qt::CaseInsensitive)) {
					continue;
				}
				merged.push_back(QStringLiteral("=== [%1] %2 ===\n%3")
					.arg(meta.id, meta.name, log));
			}
			const auto combined = merged.isEmpty()
				? Spark::Tr(
					"No plugin console output yet. Enable a plugin or save a .plugin file with Hot-Reload ON.",
					"Логи плагинов пока пусты. Включите плагин или сохраните файл .plugin при включённом Hot-Reload.",
					"Noch keine Plugin-Ausgaben. Aktiviere ein Plugin oder speichere eine .plugin-Datei.")
				: merged.join(QStringLiteral("\n\n"));
			if (logField->getLastText() != combined) {
				logField->setText(combined);
			}
		};
		refreshLogs();

		filterInput->changes() | rpl::on_next([=] {
			refreshLogs();
		}, filterInput->lifetime());

		const auto pollTimer = box->lifetime().make_state<base::Timer>([=] {
			refreshLogs();
		});
		pollTimer->callEach(1200);

		::Settings::AddButtonWithIcon(
			layout,
			Spark::TrValue(
				"Scaffold New Starter Plugin (.plugin)",
				"Создать шаблон нового плагина (.plugin)",
				"Neues Starter-Plugin erstellen (.plugin)"),
			st::settingsButton,
			{ &st::menuIconCustomize }
		)->setClickedCallback([=] {
			const auto dir = SparkSettings::pluginsDir();
			QDir().mkpath(dir);
			const auto stamp = QDateTime::currentDateTime().toString(QStringLiteral("HHmmss"));
			const auto id = QStringLiteral("spark_starter_%1").arg(stamp);
			const auto filePath = dir + QLatin1Char('/') + id + QStringLiteral(".plugin");
			QFile f(filePath);
			if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
				const QByteArray code = QStringLiteral(
					"__id__ = \"%1\"\n"
					"__name__ = \"Spark Starter (%2)\"\n"
					"__description__ = \"Generated by Spark Plugin Dev Console\"\n"
					"__author__ = \"You\"\n"
					"__version__ = \"1.0.0\"\n"
					"__min_version__ = \"11.12.0\"\n\n"
					"from base_plugin import BasePlugin\n"
					"from ui.settings import Header, Switch\n"
					"from ui.bulletin import BulletinHelper\n\n"
					"class StarterPlugin(BasePlugin):\n"
					"    def on_plugin_load(self):\n"
					"        self.log(\"Starter plugin loaded!\")\n"
					"        BulletinHelper.show_info(\"Spark Starter Plugin loaded!\")\n\n"
					"    def create_settings(self):\n"
					"        return [\n"
					"            Header(text=\"Starter Options\"),\n"
					"            Switch(key=\"enabled\", text=\"Enable Example Hook\", default=True),\n"
					"        ]\n"
				).arg(id, stamp).toUtf8();
				f.write(code);
				f.close();
				HotReloader().syncWatchedPaths();
				auto &engine = Plugins::PythonEngine::instance();
				const auto meta = engine.classify(filePath);
				if (meta.enabled()) {
					engine.requestLoad(meta, accountId, {});
				}
				QDesktopServices::openUrl(QUrl::fromLocalFile(dir));
				box->showToast(Spark::Tr(
					"Created & loaded %1.plugin!",
					"Создан и загружен %1.plugin!",
					"%1.plugin erstellt & geladen!").arg(id));
				refreshLogs();
			}
		});

		::Settings::AddButtonWithIcon(
			layout,
			Spark::TrValue("Reload All Loaded Plugins", "Перезагрузить все активные плагины", "Alle geladenen Plugins neu laden"),
			st::settingsButton,
			{ &st::menuIconRestore }
		)->setClickedCallback([=] {
			auto &engine = Plugins::PythonEngine::instance();
			const auto loaded = engine.loadedPlugins(accountId);
			for (const auto &meta : loaded) {
				engine.requestReload(meta, accountId, {});
			}
			box->showToast(Spark::Tr(
				"Reloading %1 plugins…",
				"Перезагрузка %1 плагинов…",
				"%1 Plugins werden neu geladen…").arg(loaded.size()));
			refreshLogs();
		});

		box->addLeftButton(
			Spark::TrValue("Copy Logs", "Копировать", "Kopieren"),
			[=] {
				QGuiApplication::clipboard()->setText(logField->getLastText());
				box->showToast(Spark::Tr("Console logs copied.", "Логи консоли скопированы.", "Konsolen-Logs kopiert."));
			});
		box->addButton(
			Spark::TrValue("Clear", "Очистить", "Leeren"),
			[=] {
				auto &engine = Plugins::PythonEngine::instance();
				for (const auto &meta : engine.discoverPlugins()) {
					engine.clearConsoleLog(meta.id);
				}
				refreshLogs();
			});
		box->addButton(
			Spark::TrValue("Close", "Закрыть", "Schließen"),
			[box] { box->closeBox(); });
	});

	controller->show(std::move(box), ::Ui::LayerOption::KeepOther);
}

// ---------------------------------------------------------------------------
// #12 Spark Setup Wizard (3-step Onboarding)
// ---------------------------------------------------------------------------
void ShowSparkSetupWizardBox(
		Window::SessionController *controller,
		bool markCompletedOnFinish) {
	if (!controller) {
		return;
	}
	const auto weakCtrl = base::make_weak(controller);

	auto box = Box([=](not_null<::Ui::GenericBox*> box) {
		struct WizardState {
			int step = 0; // 0, 1, 2
			int privacyPreset = 0; // 0=Balanced, 1=Max Ghost, 2=Streamer Safe
			bool localPremium = Spark::PowerTools::localPremiumBadge();
			QString aiLang = SparkSettings::aiTargetLanguage();
		};
		const auto st = box->lifetime().make_state<WizardState>();

		box->setWidth(st::boxWideWidth);
		box->setTitle(Spark::TrValue(
			"Welcome to Spark Desktop 3.0",
			"Добро пожаловать в Spark Desktop 3.0",
			"Willkommen bei Spark Desktop 3.0"));

		const auto layout = box->verticalLayout();

		const auto stepTabs = box->addRow(
			object_ptr<::Ui::SettingsSlider>(box, st::settingsSlider),
			st::settingsBigScalePadding);
		stepTabs->addSection(Spark::Tr("1. Privacy", "1. Приватность", "1. Privatsphäre"));
		stepTabs->addSection(Spark::Tr("2. Visuals", "2. Оформление", "2. Design"));
		stepTabs->addSection(Spark::Tr("3. AI & Plugins", "3. ИИ и плагины", "3. KI & Plugins"));
		stepTabs->setActiveSectionFast(0);

		const auto step0Wrap = layout->add(object_ptr<::Ui::SlideWrap<::Ui::VerticalLayout>>(
			layout, object_ptr<::Ui::VerticalLayout>(layout)));
		const auto step1Wrap = layout->add(object_ptr<::Ui::SlideWrap<::Ui::VerticalLayout>>(
			layout, object_ptr<::Ui::VerticalLayout>(layout)));
		const auto step2Wrap = layout->add(object_ptr<::Ui::SlideWrap<::Ui::VerticalLayout>>(
			layout, object_ptr<::Ui::VerticalLayout>(layout)));

		// Step 1: Privacy & Anti-Delete
		{
			const auto p = step0Wrap->entity();
			::Ui::AddSkip(p);
			p->add(
				object_ptr<::Ui::FlatLabel>(
					p,
					Spark::TrValue(
						"Choose your starting privacy profile. You can fine-tune every toggle anytime in Spark Settings.",
						"Выберите стартовый профиль приватности. Любой параметр можно изменить в настройках Spark.",
						"Wähle dein Start-Datenschutzprofil. Jede Option lässt sich jederzeit in den Spark-Einstellungen anpassen."),
					st::boxLabel),
				st::boxRowPadding);

			const auto group = std::make_shared<::Ui::RadioenumGroup<int>>(0);
			p->add(object_ptr<::Ui::Radioenum<int>>(p, group, 0,
				Spark::Tr("Balanced Daily Driver (Anti-Delete ON, Ghost OFF)", "Сбалансированный (Анти-удаление ВКЛ, Призрак ВЫКЛ)", "Ausgewogen (Anti-Delete EIN, Geist AUS)"),
				st::defaultCheckbox), st::boxRowPadding);
			p->add(object_ptr<::Ui::Radioenum<int>>(p, group, 1,
				Spark::Tr("Maximum Stealth Ghost (No Read Receipts / Typing / Story Views)", "Максимум приватности (Скрыть чтение, набор, просмотры историй)", "Maximaler Geistmodus (Keine Lesebestätigungen / Tippen)"),
				st::defaultCheckbox), st::boxRowPadding);
			p->add(object_ptr<::Ui::Radioenum<int>>(p, group, 2,
				Spark::Tr("Streamer Safe (Selective Sidebar & Media Blur + Auto-OBS)", "Для стримеров (Умное размытие сайдбара, медиа и авто-OBS)", "Streamer-Sicher (Seitenleisten- & Medien-Unschärfe + OBS)"),
				st::defaultCheckbox), st::boxRowPadding);
			group->setChangedCallback([st](int v) { st->privacyPreset = v; });
		}

		// Step 2: Visual Studio & Local Premium
		{
			const auto p = step1Wrap->entity();
			::Ui::AddSkip(p);
			p->add(
				object_ptr<::Ui::FlatLabel>(
					p,
					Spark::TrValue(
						"Customize your UI appearance, glass wallpaper, and Local Telegram Premium perks.",
						"Настройте внешний вид интерфейса, стеклянные обои и локальные фишки Telegram Premium.",
						"Passe dein Design, Glas-Hintergrundbilder und lokale Telegram-Premium-Funktionen an."),
					st::boxLabel),
				st::boxRowPadding);

			const auto premToggle = ::Settings::AddButtonWithIcon(
				p,
				Spark::TrValue(
					"Enable Local Telegram Premium (Emoji Status, Icons, Local Whisper A->)",
					"Включить локальный Telegram Premium (статус, иконки, локальный Whisper)",
					"Lokales Telegram Premium aktivieren (Status, Icons, lokales Whisper)"),
				st::settingsButtonNoIcon);
			premToggle->toggleOn(rpl::single(st->localPremium));
			premToggle->toggledChanges() | rpl::on_next([st](bool on) {
				st->localPremium = on;
			}, premToggle->lifetime());

			::Settings::AddButtonWithIcon(
				p,
				Spark::TrValue("Open Theme & Wallpaper Studio…", "Открыть студию тем и обоев…", "Design- & Hintergrund-Studio öffnen…"),
				st::settingsButton,
				{ &st::menuIconPalette }
			)->setClickedCallback([weakCtrl] {
				if (const auto ctrl = weakCtrl.get()) {
					ShowThemeStudioBox(ctrl, nullptr);
				}
			});
		}

		// Step 3: On-Device AI & Plugins
		{
			const auto p = step2Wrap->entity();
			::Ui::AddSkip(p);
			const auto llmReady = !SparkSettings::llmModelPath().isEmpty()
				&& QFileInfo::exists(SparkSettings::llmModelPath());
			const auto whisperReady = !SparkSettings::whisperModelPath().isEmpty()
				&& QFileInfo::exists(SparkSettings::whisperModelPath());
			p->add(
				object_ptr<::Ui::FlatLabel>(
					p,
					rpl::single(Spark::Tr(
						"Bundled On-Device AI Status:\n• Local LLM (Qwen2.5-0.5B): %1\n• Local Whisper Voice STT: %2\n\nEverything runs 100% offline with zero telemetry.",
						"Статус встроенного локального ИИ:\n• Локальная LLM (Qwen2.5-0.5B): %1\n• Локальный Whisper (голос в текст): %2\n\nВсё работает 100% офлайн без телеметрии.",
						"Integrierter Offline-KI-Status:\n• Lokales LLM (Qwen2.5-0.5B): %1\n• Lokales Whisper (Sprache-zu-Text): %2\n\nAlles läuft 100% offline ohne Telemetrie.")
						.arg(llmReady ? QStringLiteral("Ready ✓") : QStringLiteral("Downloadable in AI Model Hub"))
						.arg(whisperReady ? QStringLiteral("Ready ✓") : QStringLiteral("Downloadable in AI Model Hub"))),
					st::boxLabel),
				st::boxRowPadding);

			::Settings::AddButtonWithIcon(
				p,
				Spark::TrValue("Browse Extera / Spark Plugin Marketplace…", "Открыть магазин плагинов Extera / Spark…", "Extera- / Spark-Plugin-Marktplatz öffnen…"),
				st::settingsButton,
				{ &st::menuIconCustomize }
			)->setClickedCallback([weakCtrl] {
				if (const auto ctrl = weakCtrl.get()) {
					ShowPluginMarketplaceBox(ctrl, nullptr);
				}
			});
		}

		const auto syncStep = [=](int s) {
			st->step = s;
			step0Wrap->toggle(s == 0, anim::type::instant);
			step1Wrap->toggle(s == 1, anim::type::instant);
			step2Wrap->toggle(s == 2, anim::type::instant);
		};
		syncStep(0);

		stepTabs->sectionActivated() | rpl::on_next([syncStep](int s) {
			syncStep(s);
		}, stepTabs->lifetime());

		box->addButton(
			Spark::TrValue("Finish & Apply", "Готово и применить", "Fertig & Anwenden"),
			[box, st, markCompletedOnFinish] {
				SparkSettings::setSaveSelfDeleted(true);
				SparkSettings::setSaveTtlExpiredMessages(true);
				if (st->privacyPreset == 1) {
					SparkSettings::setGhostSubModes(kAllGhostSubModes);
				} else if (st->privacyPreset == 2) {
					NextGen::setSelectiveStreamerBlur(true);
					NextGen::setStreamerBlurChatMedia(true);
					NextGen::setAutoDetectStreamingApps(true);
				}
				Spark::PowerTools::setLocalPremiumBadge(st->localPremium);
				if (markCompletedOnFinish) {
					QSettings settings;
					settings.setValue(QStringLiteral("Spark/WizardCompletedV3"), true);
				}
				box->showToast(Spark::Tr(
					"Spark 3.0 configured! Press Ctrl+K anytime for Command Palette.",
					"Spark 3.0 настроен! Нажмите Ctrl+K в любой момент для палитры команд.",
					"Spark 3.0 eingerichtet! Drücke jederzeit Ctrl+K für die Befehlspalette."));
				box->closeBox();
			});

		box->addLeftButton(
			Spark::TrValue("Skip", "Пропустить", "Überspringen"),
			[box, markCompletedOnFinish] {
				if (markCompletedOnFinish) {
					QSettings settings;
					settings.setValue(QStringLiteral("Spark/WizardCompletedV3"), true);
				}
				box->closeBox();
			});
	});

	controller->show(std::move(box), ::Ui::LayerOption::KeepOther);
}

void MaybeShowFirstRunWizard(Window::SessionController *controller) {
	if (!controller || SparkSettings::streamerMode()) {
		return;
	}
	QSettings s;
	if (s.value(QStringLiteral("Spark/WizardCompletedV3"), false).toBool()) {
		return;
	}
	ShowSparkSetupWizardBox(controller, true);
}

} // namespace Spark::Ui
#endif // SPARK_DESKTOP_BUILD
