#include "spark/ui/spark_settings_box.h"

#include "spark/features/anti_delete_controller.h"
#include "spark/features/spark_local_premium.h"
#include "spark/features/spark_media_radar.h"
#include "spark/features/spark_nextgen.h"
#include "spark/features/spark_power_tools.h"
#include "spark/media/spark_media_studio.h"
#include "spark/spark_host.h"
#include "spark/spark_i18n.h"
#include "spark/spark_runtime.h"
#include "spark/spark_settings.h"
#include "spark/ui/command_palette_box.h"
#include "spark/ui/plugin_settings_box.h"
#include "spark/ui/spark_batch3_ui.h"
#include "spark/ui/spark_font_manager_box.h"
#include "spark/ui/spark_nextgen_ui.h"
#include "spark/ui/spark_power_boxes.h"
#include "spark/ui/spark_theme_studio.h"
#include "spark/theme/spark_surface_theme.h"
#include "spark/ui/spark_v3_storage_insights.h"
#include "spark/ui/spark_v3_vault_cart.h"
#include "spark/ui/spark_v3_workspaces_dev.h"

#include <QtCore/QFileInfo>
#include <QtCore/QPointer>

#include <rpl/rpl.h>

#include <algorithm>
#include <unordered_set>
#include <utility>
#include <vector>

#if defined(SPARK_DESKTOP_BUILD)
#include "spark/ai/spark_embedding_engine.h"
#include "spark/ai/spark_llama_engine.h"
#include "spark/ai/spark_whisper_engine.h"
#include "spark/plugins/spark_plugin_engine.h"

#include "boxes/abstract_box.h"
#include "boxes/peers/edit_peer_color_box.h"
#include "core/application.h"
#include "core/core_settings.h"
#include "core/file_utilities.h"
#include "data/data_user.h"
#include "info/profile/info_profile_emoji_status_panel.h"
#include "main/main_account.h"
#include "main/main_domain.h"
#include "main/main_session.h"
#include "settings.h"
#include "settings/settings_common.h"
#include "settings/settings_common_session.h"
#include "ui/boxes/confirm_box.h"
#include "ui/boxes/single_choice_box.h"
#include "ui/chat/chat_style.h"
#include "ui/chat/chat_theme.h"
#include "ui/layers/generic_box.h"
#include "ui/painter.h"
#include "ui/toast/toast.h"
#include "ui/ui_utility.h"
#include "ui/vertical_list.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/checkbox.h"
#include "ui/widgets/continuous_sliders.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/widgets/labels.h"
#include "ui/widgets/popup_menu.h"
#include "ui/wrap/slide_wrap.h"
#include "ui/wrap/vertical_layout.h"
#include "window/window_controller.h"
#include "window/window_session_controller.h"
#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "styles/style_settings.h"
#include "styles/style_widgets.h"

#include <QtCore/QDir>
#include <QtCore/QThread>
#include <QtGui/QClipboard>
#include <QtGui/QGuiApplication>
#include <QtGui/QLinearGradient>
#include <QtGui/QPainterPath>
#else // SPARK_DESKTOP_BUILD
#include <QtCore/QSignalBlocker>
#include <QtWidgets/QApplication>
#include <QtWidgets/QCheckBox>
#include <QtWidgets/QDialogButtonBox>
#include <QtWidgets/QFileDialog>
#include <QtWidgets/QGroupBox>
#include <QtWidgets/QLabel>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QScrollArea>
#include <QtWidgets/QSpinBox>
#include <QtWidgets/QTabWidget>
#include <QtWidgets/QVBoxLayout>
#endif // SPARK_DESKTOP_BUILD

namespace Spark::Ui {

#if defined(SPARK_DESKTOP_BUILD)
namespace {

constexpr auto kDefaultBubbleRadius = 17;
constexpr auto kMinBubbleRadius = 4;
constexpr auto kMaxBubbleRadius = 24;

void ShowSparkLayerBox(
		Window::SessionController *controller,
		QWidget *contextWidget,
		object_ptr<::Ui::BoxContent> box) {
	if (controller) {
		controller->show(std::move(box), ::Ui::LayerOption::KeepOther);
		return;
	}
	if (contextWidget && Core::IsAppLaunched()) {
		if (const auto window = Core::App().findWindow(contextWidget)) {
			window->show(std::move(box), ::Ui::LayerOption::KeepOther);
			return;
		}
	}
	::Ui::show(std::move(box), ::Ui::LayerOption::KeepOther);
}

void ShowSparkToast(
		Window::SessionController *controller,
		QWidget *contextWidget,
		const QString &text) {
	if (controller) {
		controller->showToast(text);
		return;
	}
	if (contextWidget && Core::IsAppLaunched()) {
		if (const auto window = Core::App().findWindow(contextWidget)) {
			window->showToast(text);
			return;
		}
	}
	if (contextWidget && contextWidget->window()) {
		::Ui::Toast::Show(contextWidget->window(), text);
	} else {
		::Ui::Toast::Show(text);
	}
}

[[nodiscard]] QPainterPath MakeFourPointStarPath(
		QPointF center,
		float64 outerRadius,
		float64 waistFactor = 0.08) {
	const auto c = outerRadius * waistFactor;
	auto path = QPainterPath();
	path.moveTo(center.x(), center.y() - outerRadius);
	path.quadTo(
		center.x() + c,
		center.y() - c,
		center.x() + outerRadius,
		center.y());
	path.quadTo(
		center.x() + c,
		center.y() + c,
		center.x(),
		center.y() + outerRadius);
	path.quadTo(
		center.x() - c,
		center.y() + c,
		center.x() - outerRadius,
		center.y());
	path.quadTo(
		center.x() - c,
		center.y() - c,
		center.x(),
		center.y() - outerRadius);
	path.closeSubpath();
	return path;
}

[[nodiscard]] QString DeletedIndicatorLabel(DeletedIndicator value) {
	switch (value) {
	case DeletedIndicator::TrashBadge:
		return Spark::Tr("Badge Only", "Только значок", "Nur Symbol");
	case DeletedIndicator::DimmedBubble:
		return Spark::Tr(
			"Dimmed Bubble",
			"Затемнённое сообщение",
			"Abgedunkelte Sprechblase");
	case DeletedIndicator::TrashBadgeAndDimmedBubble:
		return Spark::Tr(
			"Badge & Dimmed Bubble",
			"Значок и затемнение",
			"Symbol & abgedunkelte Sprechblase");
	}
	return Spark::Tr(
		"Badge & Dimmed Bubble",
		"Значок и затемнение",
		"Symbol & abgedunkelte Sprechblase");
}

[[nodiscard]] int DeletedIndicatorToIndex(DeletedIndicator value) {
	switch (value) {
	case DeletedIndicator::TrashBadge:
		return 0;
	case DeletedIndicator::DimmedBubble:
		return 1;
	case DeletedIndicator::TrashBadgeAndDimmedBubble:
		return 2;
	}
	return 2;
}

[[nodiscard]] DeletedIndicator IndexToDeletedIndicator(int index) {
	switch (index) {
	case 0:
		return DeletedIndicator::TrashBadge;
	case 1:
		return DeletedIndicator::DimmedBubble;
	default:
		return DeletedIndicator::TrashBadgeAndDimmedBubble;
	}
}

struct DoubleClickOption {
	DoubleClickAction action;
	const char *en;
	const char *ru;
	const char *de;
};

constexpr DoubleClickOption kDoubleClickOptions[] = {
	{ DoubleClickAction::UpstreamDefault, "Default", "По умолчанию", "Standard" },
	{ DoubleClickAction::Reply, "Reply", "Ответить", "Antworten" },
	{ DoubleClickAction::QuickReact, "Quick React", "Быстрая реакция", "Schnellreaktion" },
	{ DoubleClickAction::EditOrReply, "Edit Own / Reply", "Изменить своё / Ответить", "Eigenes bearbeiten / Antworten" },
	{ DoubleClickAction::CopyText, "Copy Text", "Копировать текст", "Text kopieren" },
	{ DoubleClickAction::RepeatMessage, "Repeat (+1)", "Повторить (+1)", "Wiederholen (+1)" },
	{ DoubleClickAction::TranslateAi, "Translate (Spark AI)", "Перевести (Spark ИИ)", "Übersetzen (Spark KI)" },
	{ DoubleClickAction::BookmarkLocally, "Bookmark Locally ★", "В закладки ★", "Lokal merken ★" },
	{ DoubleClickAction::Disabled, "Disabled", "Отключено", "Deaktiviert" },
};

[[nodiscard]] QString DoubleClickActionLabel(DoubleClickAction action) {
	for (const auto &option : kDoubleClickOptions) {
		if (option.action == action) {
			return Spark::Tr(option.en, option.ru, option.de);
		}
	}
	return Spark::Tr("Default", "По умолчанию", "Standard");
}

struct BackdropMaterialOption {
	WindowBackdropMaterial value;
	const char *en;
	const char *ru;
	const char *de;
};

constexpr BackdropMaterialOption kBackdropMaterialOptions[] = {
	{ WindowBackdropMaterial::Default, "Default", "По умолчанию", "Standard" },
	{ WindowBackdropMaterial::Mica, "Mica", "Mica", "Mica" },
	{ WindowBackdropMaterial::Acrylic, "Acrylic", "Acrylic", "Acrylic" },
	{ WindowBackdropMaterial::MicaAlt, "Mica Alt", "Mica Alt", "Mica Alt" },
};

[[nodiscard]] QString BackdropMaterialLabel(WindowBackdropMaterial value) {
	for (const auto &option : kBackdropMaterialOptions) {
		if (option.value == value) {
			return Spark::Tr(option.en, option.ru, option.de);
		}
	}
	return Spark::Tr("Default", "По умолчанию", "Standard");
}

struct DownloadPresetOption {
	DownloadSpeedPreset value;
	const char *en;
	const char *ru;
	const char *de;
};

constexpr DownloadPresetOption kDownloadPresetOptions[] = {
	{
		DownloadSpeedPreset::Standard,
		"Standard (8 sessions)",
		"Стандартная (8 сессий)",
		"Standard (8 Sitzungen)",
	},
	{
		DownloadSpeedPreset::Fast,
		"Fast (12 sessions)",
		"Быстрая (12 сессий)",
		"Schnell (12 Sitzungen)",
	},
	{
		DownloadSpeedPreset::Turbo,
		"Turbo (16 sessions)",
		"Турбо (16 сессий)",
		"Turbo (16 Sitzungen)",
	},
};

[[nodiscard]] QString DownloadPresetLabel(DownloadSpeedPreset value) {
	for (const auto &option : kDownloadPresetOptions) {
		if (option.value == value) {
			return Spark::Tr(option.en, option.ru, option.de);
		}
	}
	return Spark::Tr(
		"Standard (8 sessions)",
		"Стандартная (8 сессий)",
		"Standard (8 Sitzungen)");
}

struct TargetLanguageOption {
	const char *stored;
	const char *en;
	const char *ru;
	const char *de;
};

constexpr TargetLanguageOption kTargetLanguageOptions[] = {
	{ "Russian", "Russian", "Русский", "Russisch" },
	{ "English", "English", "Английский", "Englisch" },
	{ "German", "German", "Немецкий", "Deutsch" },
	{ "Spanish", "Spanish", "Испанский", "Spanisch" },
	{ "French", "French", "Французский", "Französisch" },
	{ "Chinese", "Chinese", "Китайский", "Chinesisch" },
	{ "Ukrainian", "Ukrainian", "Украинский", "Ukrainisch" },
	{ "Arabic", "Arabic", "Арабский", "Arabisch" },
	{ "Italian", "Italian", "Итальянский", "Italienisch" },
	{ "Portuguese", "Portuguese", "Португальский", "Portugiesisch" },
	{ "Japanese", "Japanese", "Японский", "Japanisch" },
	{ "Korean", "Korean", "Корейский", "Koreanisch" },
	{ "Turkish", "Turkish", "Турецкий", "Türkisch" },
};

[[nodiscard]] QString TargetLanguageDisplayLabel(const QString &stored) {
	for (const auto &option : kTargetLanguageOptions) {
		if (stored == QString::fromUtf8(option.stored)) {
			return Spark::Tr(option.en, option.ru, option.de);
		}
	}
	return stored;
}

struct ModelStatusInfo {
	enum class State {
		Empty,
		Quick,
		Loading,
		Loaded,
		OnDisk,
		Missing,
	};
	State state = State::Empty;
	QString fileName;

	bool operator==(const ModelStatusInfo &) const = default;
};

[[nodiscard]] ModelStatusInfo MakeInitialModelStatus(const QString &path) {
	if (path.isEmpty()) {
		return { ModelStatusInfo::State::Empty, {} };
	}
	return { ModelStatusInfo::State::Quick, QFileInfo(path).fileName() };
}

[[nodiscard]] QString FormatModelStatus(const ModelStatusInfo &info) {
	switch (info.state) {
	case ModelStatusInfo::State::Empty:
		return Spark::Tr(
			"None · Missing",
			"Нет · Не найден",
			"Keine · Fehlt");
	case ModelStatusInfo::State::Quick:
		return info.fileName;
	case ModelStatusInfo::State::Loading:
		return Spark::Tr(
			"%1 · Loading…",
			"%1 · Загрузка…",
			"%1 · Wird geladen…").arg(info.fileName);
	case ModelStatusInfo::State::Loaded:
		return Spark::Tr(
			"%1 · Loaded",
			"%1 · Загружен",
			"%1 · Geladen").arg(info.fileName);
	case ModelStatusInfo::State::OnDisk:
		return Spark::Tr(
			"%1 · On disk",
			"%1 · На диске",
			"%1 · Auf Datenträger").arg(info.fileName);
	case ModelStatusInfo::State::Missing:
		return Spark::Tr(
			"%1 · Missing",
			"%1 · Не найден",
			"%1 · Fehlt").arg(info.fileName);
	}
	return Spark::Tr(
		"None · Missing",
		"Нет · Не найден",
		"Keine · Fehlt");
}

[[nodiscard]] ModelStatusInfo ComputeModelStatusOnWorker(
		const QString &configuredPath,
		bool engineReady,
		const QString &engineLoadedPath) {
	if (configuredPath.isEmpty()) {
		return { ModelStatusInfo::State::Empty, {} };
	}
	const auto info = QFileInfo(configuredPath);
	const auto name = info.fileName();
	if (engineReady
		&& (engineLoadedPath.isEmpty()
			|| QFileInfo(engineLoadedPath) == info)) {
		return { ModelStatusInfo::State::Loaded, name };
	}
	if (info.exists() && info.isFile()) {
		return { ModelStatusInfo::State::OnDisk, name };
	}
	return { ModelStatusInfo::State::Missing, name };
}

void PrepareModelDialogStartDir(const QString &currentModelPath) {
	if (!currentModelPath.isEmpty()) {
		const auto parentDir = QFileInfo(currentModelPath).dir();
		if (parentDir.exists()) {
			cSetDialogLastPath(parentDir.absolutePath());
			return;
		}
	}
	const auto packagedDir = QDir(cExeDir()).filePath(
		u"spark_runtime/models"_q);
	if (QDir(packagedDir).exists()) {
		cSetDialogLastPath(QDir(packagedDir).absolutePath());
		return;
	}
	const auto appModelsDir = QDir(SparkSettings::appDataDir()).filePath(
		u"models"_q);
	if (QDir(appModelsDir).exists()) {
		cSetDialogLastPath(QDir(appModelsDir).absolutePath());
	}
}

[[nodiscard]] QString SettingsEnToRu(const QString &inputLower) {
	QString out;
	out.reserve(inputLower.size());
	for (const QChar ch : inputLower) {
		switch (ch.unicode()) {
		case 'q': out.append(QChar(0x0439)); break;
		case 'w': out.append(QChar(0x0446)); break;
		case 'e': out.append(QChar(0x0443)); break;
		case 'r': out.append(QChar(0x043A)); break;
		case 't': out.append(QChar(0x0435)); break;
		case 'y': out.append(QChar(0x043D)); break;
		case 'u': out.append(QChar(0x0433)); break;
		case 'i': out.append(QChar(0x0448)); break;
		case 'o': out.append(QChar(0x0449)); break;
		case 'p': out.append(QChar(0x0437)); break;
		case '[': out.append(QChar(0x0445)); break;
		case ']': out.append(QChar(0x044A)); break;
		case 'a': out.append(QChar(0x0444)); break;
		case 's': out.append(QChar(0x044B)); break;
		case 'd': out.append(QChar(0x0432)); break;
		case 'f': out.append(QChar(0x0430)); break;
		case 'g': out.append(QChar(0x043F)); break;
		case 'h': out.append(QChar(0x0440)); break;
		case 'j': out.append(QChar(0x043E)); break;
		case 'k': out.append(QChar(0x043B)); break;
		case 'l': out.append(QChar(0x0434)); break;
		case ';': out.append(QChar(0x0436)); break;
		case '\'': out.append(QChar(0x044D)); break;
		case 'z': out.append(QChar(0x044F)); break;
		case 'x': out.append(QChar(0x0447)); break;
		case 'c': out.append(QChar(0x0441)); break;
		case 'v': out.append(QChar(0x043C)); break;
		case 'b': out.append(QChar(0x0438)); break;
		case 'n': out.append(QChar(0x0442)); break;
		case 'm': out.append(QChar(0x044C)); break;
		case ',': out.append(QChar(0x0431)); break;
		case '.': out.append(QChar(0x044E)); break;
		case '`': out.append(QChar(0x0451)); break;
		default: out.append(ch); break;
		}
	}
	return out;
}

[[nodiscard]] QString SettingsRuToEn(const QString &inputLower) {
	QString out;
	out.reserve(inputLower.size());
	for (const QChar ch : inputLower) {
		switch (ch.unicode()) {
		case 0x0439: out.append(QLatin1Char('q')); break;
		case 0x0446: out.append(QLatin1Char('w')); break;
		case 0x0443: out.append(QLatin1Char('e')); break;
		case 0x043A: out.append(QLatin1Char('r')); break;
		case 0x0435: out.append(QLatin1Char('t')); break;
		case 0x043D: out.append(QLatin1Char('y')); break;
		case 0x0433: out.append(QLatin1Char('u')); break;
		case 0x0448: out.append(QLatin1Char('i')); break;
		case 0x0449: out.append(QLatin1Char('o')); break;
		case 0x0437: out.append(QLatin1Char('p')); break;
		case 0x0445: out.append(QLatin1Char('[')); break;
		case 0x044A: out.append(QLatin1Char(']')); break;
		case 0x0444: out.append(QLatin1Char('a')); break;
		case 0x044B: out.append(QLatin1Char('s')); break;
		case 0x0432: out.append(QLatin1Char('d')); break;
		case 0x0430: out.append(QLatin1Char('f')); break;
		case 0x043F: out.append(QLatin1Char('g')); break;
		case 0x0440: out.append(QLatin1Char('h')); break;
		case 0x043E: out.append(QLatin1Char('j')); break;
		case 0x043B: out.append(QLatin1Char('k')); break;
		case 0x0434: out.append(QLatin1Char('l')); break;
		case 0x0436: out.append(QLatin1Char(';')); break;
		case 0x044D: out.append(QLatin1Char('\'')); break;
		case 0x044F: out.append(QLatin1Char('z')); break;
		case 0x0447: out.append(QLatin1Char('x')); break;
		case 0x0441: out.append(QLatin1Char('c')); break;
		case 0x043C: out.append(QLatin1Char('v')); break;
		case 0x0438: out.append(QLatin1Char('b')); break;
		case 0x0442: out.append(QLatin1Char('n')); break;
		case 0x044C: out.append(QLatin1Char('m')); break;
		case 0x0431: out.append(QLatin1Char(',')); break;
		case 0x044E: out.append(QLatin1Char('.')); break;
		case 0x0451: out.append(QLatin1Char('`')); break;
		default: out.append(ch); break;
		}
	}
	return out;
}

[[nodiscard]] bool MatchesSettingsSearch(
		const QString &haystack,
		const QString &trimmedQuery) {
	if (trimmedQuery.isEmpty()) {
		return true;
	}
	const auto haystackLower = haystack.toLower();
	const auto qLower = trimmedQuery.toLower();
	const QString variants[] = {
		qLower,
		SettingsEnToRu(qLower),
		SettingsRuToEn(qLower),
	};
	for (const auto &v : variants) {
		if (v.isEmpty()) {
			continue;
		}
		if (haystackLower.contains(v)) {
			return true;
		}
		const auto tokens = v.split(QLatin1Char(' '), Qt::SkipEmptyParts);
		if (tokens.size() > 1) {
			bool all = true;
			for (const auto &tok : tokens) {
				if (!haystackLower.contains(tok)) {
					all = false;
					break;
				}
			}
			if (all) {
				return true;
			}
		}
	}
	return false;
}

enum class SparkSettingsPage : int {
	All = 0,
	Privacy = 1,
	Appearance = 2,
	Premium = 3,
	Ai = 4,
	Media = 5,
	Plugins = 6,
	Crm = 7,
	Tools = 8,
};

void ShowPeerMenuPinsConfigBox(
		Window::SessionController *controller,
		QWidget *contextWidget) {
	ShowSparkLayerBox(
		controller,
		contextWidget,
		Box([=](not_null<::Ui::GenericBox*> box) {
			box->setTitle(Spark::TrValue(
				"Pinned Peer Menu Actions",
				"Закреплённые пункты меню чата",
				"Angeheftete Chat-Menüeinträge"));
			box->setWidth(st::boxWideWidth);
			box->addRow(
				object_ptr<::Ui::FlatLabel>(
					box,
					Spark::TrValue(
						"Checked actions stay at the top level of the chat right-click menu. Unchecked actions stay neatly grouped under Spark Tools.",
						"Отмеченные действия отображаются в корне ПКМ-меню чата. Остальные аккуратно сгруппированы в подменю «Spark: Инструменты».",
						"Ausgewählte Aktionen bleiben oben im Chat-Kontextmenü. Alle anderen werden unter „Spark-Werkzeuge“ gruppiert."),
					st::boxLabel));
			::Ui::AddSkip(box->verticalLayout());

			struct PinOption {
				const char *id;
				const char *en;
				const char *ru;
				const char *de;
			};
			constexpr PinOption kPinOptions[] = {
				{ "split", "Split Window", "Разделить окно", "Fenster teilen" },
				{ "snooze", "Snooze Chat", "Отложить чат (Snooze)", "Chat zurückstellen" },
				{ "ghost", "Ghost Mode", "Режим призрака", "Geistermodus" },
				{ "note", "Private Chat Note", "Приватная заметка", "Private Chat-Notiz" },
				{ "crm", "Peer CRM Tag", "CRM-тег чата", "Chat-CRM-Tag" },
				{ "streamer_allow", "Allow in Streamer Blur", "Разрешить на стриме", "Im Streamer-Modus erlauben" },
				{ "archive", "Offline Chat Archive", "Офлайн-архив чата", "Offline-Chat-Archiv" },
				{ "activity", "Persistent Activity", "Постоянная активность", "Dauerhafte Aktivität" },
				{ "drip", "Drip Send Queue", "Отложенная очередь (Drip)", "Drip-Warteschlange" },
				{ "identity", "Name & @username History", "История имён и @username", "Namens- & @username-Verlauf" },
				{ "studio", "Voice & Video Circle Studio", "Студия голоса и кружков", "Sprach- & Videokreis-Studio" },
				{ "wasapi", "Record PC System Audio", "Запись звука ПК (WASAPI)", "PC-Systemaudio aufnehmen" },
			};
			auto checks = std::make_shared<std::vector<std::pair<QString, ::Ui::Checkbox*>>>();
			for (const auto &opt : kPinOptions) {
				const auto id = QString::fromLatin1(opt.id);
				const auto cb = box->addRow(
					object_ptr<::Ui::Checkbox>(
						box,
						Spark::Tr(opt.en, opt.ru, opt.de),
						NextGen::isPeerMenuActionPinned(id),
						st::defaultBoxCheckbox));
				checks->emplace_back(id, cb);
			}
			box->addButton(
				Spark::TrValue("Save", "Сохранить", "Speichern"),
				[=] {
					QStringList pinned;
					for (const auto &[id, cb] : *checks) {
						if (cb && cb->checked()) {
							pinned.push_back(id);
						}
					}
					NextGen::setPinnedPeerMenuActions(pinned);
					ShowSparkToast(
						controller,
						contextWidget,
						Spark::Tr(
							"Peer context menu pins saved (%1 pinned).",
							"Закреплённые пункты меню сохранены (%1).",
							"Angeheftete Menüeinträge gespeichert (%1).")
							.arg(pinned.size()));
					box->closeBox();
				});
			box->addButton(
				Spark::TrValue("Cancel", "Отмена", "Abbrechen"),
				[=] { box->closeBox(); });
		}));
}

void ApplyQuickSettingsPreset(
		int presetIndex,
		Window::SessionController *controller,
		QWidget *contextWidget,
		AccountId effectiveAccountId) {
	QString label;
	if (presetIndex == 0) {
		SparkSettings::setGhostSubModes(0U);
		SparkSettings::setSaveSelfDeleted(true);
		SparkSettings::setSaveTtlExpiredMessages(true);
		SparkSettings::setSanitizeUrls(true);
		NextGen::setSelectiveStreamerBlur(false);
		NextGen::setStripOutgoingMetadata(true);
		NextGen::setLinkXrayEnabled(true);
		NextGen::setShowQuickHudStrip(true);
		label = Spark::Tr("Balanced (Standard+)", "Сбалансированный (Стандарт+)", "Ausgewogen (Standard+)");
	} else if (presetIndex == 1) {
		SparkSettings::setGhostSubModes(kAllGhostSubModes);
		SparkSettings::setSendReadOnOutgoing(false);
		SparkSettings::setSaveSelfDeleted(true);
		SparkSettings::setSaveTtlExpiredMessages(true);
		SparkSettings::setSanitizeUrls(true);
		SparkSettings::setStripZeroWidthWatermarks(true);
		NextGen::setStripOutgoingMetadata(true);
		NextGen::setLinkXrayEnabled(true);
		NextGen::setPeerIdentityLogEnabled(true);
		if (effectiveAccountId != 0 && hasHost(effectiveAccountId)) {
			host(effectiveAccountId).sendAccountUpdateStatus(true);
		}
		label = Spark::Tr("Full Ghost", "Полный Призрак", "Voller Geistermodus");
	} else if (presetIndex == 2) {
		NextGen::setSelectiveStreamerBlur(true);
		NextGen::setAutoDetectStreamingApps(true);
		NextGen::setStreamerBlurChatMedia(true);
		SparkSettings::setHideStoriesShelf(true);
		SparkSettings::setHideSponsoredMessages(true);
		NextGen::setPersonaShieldEnabled(true);
		NextGen::setConfirmPublicGroupSend(true);
		label = Spark::Tr("Streamer Safe", "Стример (Защита эфира)", "Streamer-Schutz");
	} else {
		NextGen::setShowQuickHudStrip(true);
		NextGen::setPuntoShortcutEnabled(true);
		NextGen::setTextSnippetsEnabled(true);
		NextGen::setShowStickyNoteBarInChat(true);
		NextGen::setLocalIpcEnabled(true);
		SparkSettings::setShowProfilePeerIdAndDc(true);
		SparkSettings::setSendMediaUncompressedByDefault(true);
		label = Spark::Tr("Power Dev", "Разработчик (Power Dev)", "Power-Entwickler");
	}
	ShowSparkToast(
		controller,
		contextWidget,
		Spark::Tr(
			"Applied Spark preset: %1",
			"Применён пресет Spark: %1",
			"Spark-Profil angewendet: %1").arg(label));
}

void BuildSparkSettingsContent(
		not_null<::Ui::VerticalLayout*> container,
		Window::SessionController *controller,
		AccountId accountId,
		SparkSettingsPage page = SparkSettingsPage::All,
		Fn<void(::Settings::Type)> showOther = nullptr) {
	const auto isHub = (page == SparkSettingsPage::All && showOther != nullptr);
	const auto wantPage = [page](SparkSettingsPage p) {
		return (page == SparkSettingsPage::All) || (page == p);
	};
	const auto effectiveAccountId = accountId
		? accountId
		: controller
		? static_cast<AccountId>(controller->session().userId().bare)
		: AccountId(0);

	const auto weakContainer = base::make_weak(container.get());
	const auto weakController = base::make_weak(controller);

	const auto mainChanges = container->lifetime().make_state<
		rpl::event_stream<QString>
	>();
	SparkSettings::changes(
	) | rpl::on_next([=](QString key) {
		crl::on_main(weakContainer, [=, key = std::move(key)] {
			mainChanges->fire_copy(key);
		});
	}, container->lifetime());

	MediaRadar::ensureLoaded();
	MediaRadar::radarChanged(
	) | rpl::on_next([=] {
		crl::on_main(weakContainer, [=] {
			mainChanges->fire_copy(u"mediaRadar"_q);
		});
	}, container->lifetime());

	if (controller != nullptr) {
		PowerTools::ensureLoaded();
	}
	NextGen::ensureInitialized();

	struct SearchRowEntry {
		::Ui::SlideWrap<::Ui::VerticalLayout> *wrap = nullptr;
		::Ui::VerticalLayout *inner = nullptr;
		::Ui::SettingsButton *button = nullptr;
		QString keywords;
		int sectionId = 0;
	};
	struct SearchSectionEntry {
		::Ui::SlideWrap<::Ui::VerticalLayout> *headerWrap = nullptr;
		::Ui::VerticalLayout *headerInner = nullptr;
		::Ui::SlideWrap<::Ui::VerticalLayout> *footerWrap = nullptr;
		::Ui::VerticalLayout *footerInner = nullptr;
		QString sectionKeywords;
		int id = 0;
	};
	struct SettingsSearchState {
		std::vector<SearchRowEntry> rows;
		std::vector<SearchSectionEntry> sections;
		int currentSectionId = 0;
		::Ui::SlideWrap<::Ui::VerticalLayout> *emptyWrap = nullptr;
		::Ui::VerticalLayout *emptyInner = nullptr;
	};
	const auto searchState = container->lifetime().make_state<SettingsSearchState>();

	::Ui::InputField *searchField = nullptr;
	::Ui::SlideWrap<::Ui::VerticalLayout> *hubWrap = nullptr;
	::Ui::SlideWrap<::Ui::VerticalLayout> *allSectionsWrap = nullptr;
	::Ui::VerticalLayout *sectionsContainer = container.get();

	if (page == SparkSettingsPage::All) {
		::Ui::AddSkip(container);
		searchField = container->add(
			object_ptr<::Ui::InputField>(
				container,
				st::defaultInputField,
				Spark::TrValue(
					"Search all Spark settings...",
					"Поиск по всем настройкам Spark...",
					"Alle Spark-Einstellungen durchsuchen..."),
				QString()),
			st::boxRowPadding);

		if (isHub) {
			auto hubInnerObj = object_ptr<::Ui::VerticalLayout>(container);
			const auto hubInner = hubInnerObj.data();

			::Ui::AddSkip(hubInner);
			::Ui::AddSubsectionTitle(
				hubInner,
				Spark::TrValue(
					"Quick Presets",
					"Быстрые пресеты (1 клик)",
					"Schnellprofile (1 Klick)"));
			const auto addPresetBtn = [&](
					const char *en,
					const char *ru,
					const char *de,
					const char *subEn,
					const char *subRu,
					const char *subDe,
					const style::icon *icon,
					int idx) {
				const auto btn = ::Settings::AddButtonWithLabel(
					hubInner,
					Spark::TrValue(en, ru, de),
					Spark::TrValue(subEn, subRu, subDe),
					st::settingsButton,
					{ icon });
				btn->setClickedCallback([=] {
					ApplyQuickSettingsPreset(
						idx,
						weakController.get(),
						weakContainer.get(),
						effectiveAccountId);
				});
			};
			addPresetBtn(
				"Balanced (Standard+)", "Сбалансированный (Стандарт+)", "Ausgewogen (Standard+)",
				"Anti-Delete · Link X-Ray · HUD", "Анти-удаление · X-Ray · HUD", "Löschschutz · X-Ray · HUD",
				&st::menuIconInfo, 0);
			addPresetBtn(
				"Full Ghost", "Полный Призрак", "Voller Geistermodus",
				"All stealth ON · EXIF scrub", "Вся невидимость · EXIF", "Volle Tarnung · EXIF",
				&st::menuIconStealth, 1);
			addPresetBtn(
				"Streamer Safe", "Стример (Защита эфира)", "Streamer-Schutz",
				"Sidebar blur · OBS detect · Shield", "Блюр чатов · OBS · Щит", "Unschärfe · OBS · Schutz",
				&st::menuIconStartStream, 2);
			addPresetBtn(
				"Power Dev", "Разработчик (Power Dev)", "Power-Entwickler",
				"Punto · Snippets · CRM · IPC", "Punto · Сниппеты · CRM · IPC", "Punto · Bausteine · CRM · IPC",
				&st::menuIconExperimental, 3);

			::Ui::AddSkip(hubInner);
			::Ui::AddDivider(hubInner);
			::Ui::AddSkip(hubInner);
			::Ui::AddSubsectionTitle(
				hubInner,
				Spark::TrValue(
					"Categories",
					"Разделы Spark",
					"Spark-Kategorien"));

			const auto reactiveSummary = [&](Fn<QString()> compute) {
				return rpl::single(rpl::empty) | rpl::then(
					rpl::merge(
						mainChanges->events() | rpl::to_empty,
						UiLangChanged())
				) | rpl::map(std::move(compute)) | rpl::distinct_until_changed();
			};
			const auto addHubTile = [&](
					const char *en,
					const char *ru,
					const char *de,
					const style::icon *icon,
					Fn<QString()> summaryFn,
					::Settings::Type targetType) {
				const auto btn = ::Settings::AddButtonWithLabel(
					hubInner,
					Spark::TrValue(en, ru, de),
					reactiveSummary(std::move(summaryFn)),
					st::settingsButton,
					{ icon });
				btn->setClickedCallback([showOther, targetType] {
					if (showOther) {
						showOther(targetType);
					}
				});
			};

			addHubTile(
				"Privacy, Ghost & Streamer",
				"Приватность, Призрак и Стример",
				"Datenschutz, Geist & Streamer",
				&st::menuIconStealth,
				[] {
					QStringList parts;
					if (SparkSettings::ghostSubModes() != 0U) {
						parts << Spark::Tr("Ghost ON", "Призрак ВКЛ", "Geist EIN");
					}
					if (NextGen::selectiveStreamerBlur() || SparkSettings::streamerMode()) {
						parts << Spark::Tr("Streamer", "Стример", "Streamer");
					}
					return parts.isEmpty()
						? Spark::Tr("Anti-Delete · Shield", "Анти-удаление · Защита", "Löschschutz · Schutz")
						: parts.join(u" · "_q);
				},
				SparkPrivacySettingsId());
			addHubTile(
				"Appearance, Theme & Wallpaper",
				"Внешний вид, Тема и Обои",
				"Darstellung, Design & Hintergrund",
				&st::menuIconChangeColors,
				[] {
					if (ThemeStudio::wallpaperEnabled()) {
						return Spark::Tr("Wallpaper ON", "Обои ВКЛ", "Hintergrund EIN");
					}
					if (ThemeStudio::customColorsEnabled()) {
						return Spark::Tr("Custom Palette", "Своя палитра", "Eigene Palette");
					}
					return Spark::Tr("HUD · Menu · Radius", "HUD · Меню · Углы", "HUD · Menü · Radius");
				},
				SparkAppearanceSettingsId());
			addHubTile(
				"Local Telegram Premium",
				"Локальный Telegram Premium",
				"Lokales Telegram Premium",
				&st::menuIconPremium,
				[] {
					return PowerTools::localPremiumBadge()
						? Spark::Tr("Active", "Активен", "Aktiv")
						: Spark::Tr("Off", "Выкл.", "Aus");
				},
				SparkPremiumSettingsId());
			addHubTile(
				"Local AI, Whisper & Search",
				"Локальный ИИ, Whisper и Поиск",
				"Lokale KI, Whisper & Suche",
				&st::menuIconBot,
				[] {
					const auto fn = QFileInfo(SparkSettings::llmModelPath()).fileName();
					return fn.isEmpty()
						? Spark::Tr("Model Hub", "Центр моделей", "Modell-Hub")
						: fn.left(20);
				},
				SparkAiSettingsId());
			addHubTile(
				"Composer, Voice & Media",
				"Ввод, Голос, Медиа и Радар",
				"Eingabe, Sprache, Medien & Radar",
				&st::menuIconSoundOn,
				[] {
					const int pitch = NextGen::voicePitchSemitones();
					if (pitch != 0) {
						return Spark::Tr("Pitch %1 st", "Питч %1 пт", "Tonhöhe %1 HT")
							.arg(pitch > 0 ? u"+%1"_q.arg(pitch) : QString::number(pitch));
					}
					return MediaRadar::radarEnabled()
						? Spark::Tr("Radar ON · Studio", "Радар ВКЛ · Студия", "Radar EIN · Studio")
						: Spark::Tr("Studio · Snippets", "Студия · Сниппеты", "Studio · Bausteine");
				},
				SparkMediaSettingsId());
			addHubTile(
				"Plugins & Marketplace",
				"Плагины и Магазин",
				"Plugins & Store",
				&st::menuIconExperimental,
				[] {
					return SparkSettings::pluginsEnabled()
						? Spark::Tr("Enabled · Store", "Включены · Магазин", "Aktiv · Store")
						: Spark::Tr("Disabled", "Отключены", "Deaktiviert");
				},
				SparkPluginsSettingsId());
			addHubTile(
				"CRM, Snooze & Multi-Account",
				"CRM, Snooze и Мультиаккаунт",
				"CRM, Schlummern & Multi-Konto",
				&st::menuIconChats,
				[effectiveAccountId] {
					const auto snoozed = effectiveAccountId
						? NextGen::listSnoozedChats(effectiveAccountId).size()
						: 0;
					if (snoozed > 0) {
						return Spark::Tr("%1 snoozed", "Отложено: %1", "%1 zurückgestellt").arg(snoozed);
					}
					return NextGen::personaShieldEnabled()
						? Spark::Tr("Persona Shield ON", "Щит персоны ВКЛ", "Persona-Schutz EIN")
						: Spark::Tr("Inbox · CRM · IPC", "Инбокс · CRM · IPC", "Posteingang · CRM · IPC");
				},
				SparkCrmSettingsId());
			addHubTile(
				"Backup, Bookmarks & Tools",
				"Бэкап, Закладки и Инструменты",
				"Backup, Lesezeichen & Werkzeuge",
				&st::menuIconExport,
				[] {
					return Spark::Tr(".sparkbackup.json", ".sparkbackup.json", ".sparkbackup.json");
				},
				SparkToolsSettingsId());

			::Ui::AddSkip(hubInner);
			hubWrap = container->add(
				object_ptr<::Ui::SlideWrap<::Ui::VerticalLayout>>(
					container,
					std::move(hubInnerObj)));
			hubWrap->toggle(true, anim::type::instant);
		}

		{
			auto emptyInner = object_ptr<::Ui::VerticalLayout>(container);
			searchState->emptyInner = emptyInner.data();
			::Ui::AddSkip(searchState->emptyInner);
			searchState->emptyInner->add(
				object_ptr<::Ui::FlatLabel>(
					searchState->emptyInner,
					Spark::TrValue(
						"No matching Spark settings found.",
						"Подходящие настройки Spark не найдены.",
						"Keine passenden Spark-Einstellungen gefunden."),
					st::boxLabel),
				st::boxRowPadding);
			searchState->emptyWrap = container->add(
				object_ptr<::Ui::SlideWrap<::Ui::VerticalLayout>>(
					container,
					std::move(emptyInner)));
			searchState->emptyWrap->toggle(false, anim::type::instant);
			searchState->emptyInner->setVisible(false);
		}

		if (isHub) {
			auto allInnerObj = object_ptr<::Ui::VerticalLayout>(container);
			sectionsContainer = allInnerObj.data();
			allSectionsWrap = container->add(
				object_ptr<::Ui::SlideWrap<::Ui::VerticalLayout>>(
					container,
					std::move(allInnerObj)));
			allSectionsWrap->toggle(false, anim::type::instant);
		}
	}

	const auto beginSection = [&](
			const char *en,
			const char *ru,
			const char *de,
			const QString &extra = {}) {
		auto headerInner = object_ptr<::Ui::VerticalLayout>(sectionsContainer);
		auto headerPtr = headerInner.data();
		::Ui::AddSkip(headerPtr);
		::Ui::AddSubsectionTitle(headerPtr, Spark::TrValue(en, ru, de));
		auto headerWrap = sectionsContainer->add(
			object_ptr<::Ui::SlideWrap<::Ui::VerticalLayout>>(
				sectionsContainer,
				std::move(headerInner)));
		const int id = static_cast<int>(searchState->sections.size()) + 1;
		searchState->currentSectionId = id;
		searchState->sections.push_back({
			.headerWrap = headerWrap,
			.headerInner = headerPtr,
			.sectionKeywords = u"%1 %2 %3 %4"_q.arg(
				QString::fromUtf8(en),
				QString::fromUtf8(ru),
				QString::fromUtf8(de),
				extra),
			.id = id,
		});
	};

	const auto endSectionDivider = [&](
			const char *en,
			const char *ru,
			const char *de) {
		auto footerInner = object_ptr<::Ui::VerticalLayout>(sectionsContainer);
		auto footerPtr = footerInner.data();
		::Ui::AddSkip(footerPtr);
		::Ui::AddDividerText(footerPtr, Spark::TrValue(en, ru, de));
		auto footerWrap = sectionsContainer->add(
			object_ptr<::Ui::SlideWrap<::Ui::VerticalLayout>>(
				sectionsContainer,
				std::move(footerInner)));
		if (!searchState->sections.empty()) {
			searchState->sections.back().footerWrap = footerWrap;
			searchState->sections.back().footerInner = footerPtr;
		}
	};

	const auto makeRowBox = [&](
			const QString &keywords,
			::Ui::SettingsButton *buttonRef = nullptr) -> ::Ui::VerticalLayout* {
		auto inner = object_ptr<::Ui::VerticalLayout>(sectionsContainer);
		auto innerPtr = inner.data();
		auto wrap = sectionsContainer->add(
			object_ptr<::Ui::SlideWrap<::Ui::VerticalLayout>>(
				sectionsContainer,
				std::move(inner)));
		searchState->rows.push_back({
			.wrap = wrap,
			.inner = innerPtr,
			.button = buttonRef,
			.keywords = keywords,
			.sectionId = searchState->currentSectionId,
		});
		return innerPtr;
	};

	const auto bindRowButton = [&](::Ui::SettingsButton *button) {
		if (!searchState->rows.empty()) {
			searchState->rows.back().button = button;
		}
		return button;
	};

	const auto addBoolToggle = [&](
			rpl::producer<QString> title,
			const QString &settingKey,
			const style::icon *icon,
			Fn<bool()> read,
			Fn<void(bool)> write,
			const QString &extraKeywords = {}) {
		auto stateProducer = rpl::single(
			read()
		) | rpl::then(
			mainChanges->events(
			) | rpl::filter([=](const QString &changed) {
				return settingKey.isEmpty() || changed == settingKey;
			}) | rpl::map([=] {
				return read();
			})
		) | rpl::distinct_until_changed();

		const auto rowBox = makeRowBox(settingKey + QLatin1Char(' ') + extraKeywords);
		const auto &st = icon ? st::settingsButton : st::settingsButtonNoIcon;
		const auto button = ::Settings::AddButtonWithIcon(
			rowBox,
			std::move(title),
			st,
			{ icon });
		bindRowButton(button);
		button->toggleOn(std::move(stateProducer));
		button->toggledChanges(
		) | rpl::filter([=](bool value) {
			return value != read();
		}) | rpl::on_next([=](bool value) {
			write(value);
		}, button->lifetime());
		return button;
	};

	const auto addGhostToggle = [&](
			rpl::producer<QString> title,
			GhostSubMode mode,
			const style::icon *icon,
			const QString &extraKeywords = {}) {
		const auto read = [=] {
			return SparkSettings::ghostEnabled(mode);
		};
		const auto write = [=](bool enabled) {
			auto mask = SparkSettings::ghostSubModes();
			ghostSet(mask, mode, enabled);
			SparkSettings::setGhostSubModes(mask);
			if (enabled
				&& mode == GhostSubMode::OnlineStatus
				&& effectiveAccountId != 0
				&& hasHost(effectiveAccountId)) {
				host(effectiveAccountId).sendAccountUpdateStatus(true);
			}
		};
		return addBoolToggle(
			std::move(title),
			u"ghostSubModes"_q,
			icon,
			read,
			write,
			u"ghost stealth призрак невидимость geister "_q + extraKeywords);
	};

	if (wantPage(SparkSettingsPage::Privacy)) {
	beginSection(
		"Ghost Mode & Stealth",
		"Режим призрака и невидимость",
		"Geistermodus & Tarnung");

	addGhostToggle(
		Spark::TrValue(
			"Do Not Send Read Receipts",
			"Не отправлять отчёты о прочтении",
			"Keine Lesebestätigungen senden"),
		GhostSubMode::ReadReceipts,
		&st::menuIconMarkRead,
		u"read receipts прочтение галочки lesebestätigungen"_q);
	addGhostToggle(
		Spark::TrValue(
			"Story Stealth Mode",
			"Скрытый просмотр историй",
			"Story-Tarnmodus"),
		GhostSubMode::Stories,
		&st::menuIconStealth,
		u"stories истории просмотр"_q);
	addGhostToggle(
		Spark::TrValue(
			"Hide Typing & Upload Progress",
			"Скрыть статус набора и загрузки",
			"Tipp- & Upload-Status verbergen"),
		GhostSubMode::TypingActions,
		&st::menuIconEdit,
		u"typing upload набор загрузка tipp"_q);
	addGhostToggle(
		Spark::TrValue(
			"Always Appear Offline",
			"Всегда быть не в сети",
			"Immer offline erscheinen"),
		GhostSubMode::OnlineStatus,
		&st::menuIconUserHide,
		u"offline online оффлайн онлайн не в сети"_q);
	addBoolToggle(
		Spark::TrValue(
			"Send Real Read Receipt on Reply",
			"Отправлять прочтение при ответе",
			"Lesebestätigung beim Antworten senden"),
		u"sendReadOnOutgoing"_q,
		&st::menuIconReply,
		[] { return SparkSettings::sendReadOnOutgoing(); },
		[](bool v) { SparkSettings::setSendReadOnOutgoing(v); },
		u"read reply ответ прочтение"_q);

	endSectionDivider(
		"Suppresses outbound read watermarks, story views, typing/upload "
		"indicators, and online status packets while keeping local unread "
		"counters accurate. Per-chat ghost overrides take precedence.",
		"Подавляет исходящие отчёты о прочтении, просмотры историй, "
		"индикаторы набора/загрузки и статус «в сети», сохраняя точные "
		"локальные счётчики непрочитанного. Настройки режима призрака для "
		"отдельных чатов имеют приоритет.",
		"Unterdrückt ausgehende Lesebestätigungen, Story-Aufrufe, "
		"Tipp-/Upload-Anzeigen sowie den Online-Status, während lokale "
		"Ungelesen-Zähler exakt bleiben. Chat-spezifische "
		"Geistermodus-Regeln haben Vorrang.");

	beginSection(
		"Anti-Delete & Archive",
		"Анти-удаление и архив",
		"Löschschutz & Archiv");

	addBoolToggle(
		Spark::TrValue(
			"Keep Self-Deleted Messages Locally",
			"Сохранять удалённые мной сообщения локально",
			"Selbst gelöschte Nachrichten lokal behalten"),
		u"saveSelfDeleted"_q,
		&st::menuIconDelete,
		[] { return SparkSettings::saveSelfDeleted(); },
		[](bool v) { SparkSettings::setSaveSelfDeleted(v); },
		u"anti-delete deleted удалённые анти-удаление"_q);
	addBoolToggle(
		Spark::TrValue(
			"Retain Expired Self-Destructing Messages",
			"Сохранять истёкшие самоуничтожающиеся сообщения",
			"Abgelaufene selbstzerstörende Nachrichten behalten"),
		u"saveTtlExpiredMessages"_q,
		&st::menuIconTTL,
		[] { return SparkSettings::saveTtlExpiredMessages(); },
		[](bool v) { SparkSettings::setSaveTtlExpiredMessages(v); },
		u"ttl self-destructing самоуничтожающиеся истёкшие"_q);

	{
		auto indicatorLabel = rpl::single(rpl::empty) | rpl::then(
			rpl::merge(
				mainChanges->events() | rpl::filter([](const QString &key) {
					return key == u"deletedIndicator"_q;
				}) | rpl::to_empty,
				UiLangChanged())
		) | rpl::map([] {
			return DeletedIndicatorLabel(SparkSettings::deletedIndicator());
		}) | rpl::distinct_until_changed();

		const auto rowBox = makeRowBox(u"deleted indicator badge trash значок затемнение"_q);
		const auto btn = ::Settings::AddButtonWithLabel(
			rowBox,
			Spark::TrValue(
				"Deleted Message Indicator",
				"Индикатор удалённых сообщений",
				"Anzeige gelöschter Nachrichten"),
			std::move(indicatorLabel),
			st::settingsButton,
			{ &st::menuIconInfo });
		bindRowButton(btn);
		btn->setClickedCallback([=] {
			ShowSparkLayerBox(
				weakController.get(),
				weakContainer.get(),
				Box([=](not_null<::Ui::GenericBox*> box) {
					const auto options = std::vector<QString>{
						Spark::Tr("Badge Only", "Только значок", "Nur Symbol"),
						Spark::Tr(
							"Dimmed Bubble",
							"Затемнённое сообщение",
							"Abgedunkelte Sprechblase"),
						Spark::Tr(
							"Badge & Dimmed Bubble",
							"Значок и затемнение",
							"Symbol & abgedunkelte Sprechblase"),
					};
					::SingleChoiceBox(box, {
						.title = Spark::TrValue(
							"Deleted Message Indicator",
							"Индикатор удалённых сообщений",
							"Anzeige gelöschter Nachrichten"),
						.options = options,
						.initialSelection = DeletedIndicatorToIndex(
							SparkSettings::deletedIndicator()),
						.callback = [=](int index) {
							SparkSettings::setDeletedIndicator(
								IndexToDeletedIndicator(index));
							if (weakController) {
								weakController->widget()->update();
							}
						},
					});
				}));
		});
	}

	{
		const auto rowBox = makeRowBox(u"deleted bubble opacity прозрачность удалённых deckkraft"_q);
		rowBox->add(
			object_ptr<::Ui::FlatLabel>(
				rowBox,
				Spark::TrValue(
					"Deleted Bubble Opacity",
					"Прозрачность удалённых сообщений",
					"Deckkraft gelöschter Nachrichten"),
				st::settingsExperimentalTitle),
			st::settingsExperimentalTitlePadding);

		auto sliderWithLabel = ::Settings::MakeSliderWithLabel(
			rowBox,
			st::settingsScale,
			st::settingsScaleLabel,
			st::normalFont->spacew * 2,
			st::settingsScaleLabel.style.font->width(u"100%"_q),
			true);
		rowBox->add(
			std::move(sliderWithLabel.widget),
			st::settingsBigScalePadding);
		const auto slider = sliderWithLabel.slider;
		const auto label = sliderWithLabel.label;
		constexpr auto kMinOpacity = 10;
		constexpr auto kMaxOpacity = 100;
		constexpr auto kOpacityCount = (kMaxOpacity - kMinOpacity) + 1;

		const auto currentPercent = std::clamp(
			int(base::SafeRound(SparkSettings::deletedBubbleOpacity() * 100.)),
			kMinOpacity,
			kMaxOpacity);
		label->setText(u"%1%"_q.arg(currentPercent));

		slider->setPseudoDiscrete(
			kOpacityCount,
			[](int index) { return kMinOpacity + index; },
			currentPercent,
			[=](int percent) {
				label->setText(u"%1%"_q.arg(percent));
			},
			[=](int percent) {
				label->setText(u"%1%"_q.arg(percent));
				SparkSettings::setDeletedBubbleOpacity(percent / 100.);
				if (weakController) {
					weakController->widget()->update();
				}
			});

		mainChanges->events(
		) | rpl::filter([](const QString &key) {
			return key == u"deletedBubbleOpacity"_q;
		}) | rpl::on_next([=] {
			if (slider->isChanging()) {
				return;
			}
			const auto pct = std::clamp(
				int(base::SafeRound(
					SparkSettings::deletedBubbleOpacity() * 100.)),
				kMinOpacity,
				kMaxOpacity);
			label->setText(u"%1%"_q.arg(pct));
			slider->setValue(
				(pct - kMinOpacity) / float64(kOpacityCount - 1));
		}, slider->lifetime());
	}

	addBoolToggle(
		Spark::TrValue(
			"Encrypted Local Archive (SQLCipher)",
			"Шифрованный локальный архив (SQLCipher)",
			"Verschlüsseltes lokales Archiv (SQLCipher)"),
		u"encryptedArchive"_q,
		&st::menuIconLock,
		[] { return SparkSettings::encryptedArchive(); },
		[](bool v) { SparkSettings::setEncryptedArchive(v); },
		u"sqlcipher encrypted archive архив шифрованный"_q);

	endSectionDivider(
		"Retains deleted and edited messages received by this client in "
		"a local SQLCipher database. Open \"Edit & Delete History\" from "
		"any message menu to inspect revisions.",
		"Сохраняет полученные этим клиентом удалённые и изменённые "
		"сообщения в локальной базе SQLCipher. Откройте «История правок "
		"и удалений» в меню любого сообщения для просмотра версий.",
		"Speichert empfangene gelöschte und bearbeitete Nachrichten lokal "
		"in einer SQLCipher-Datenbank. Öffnen Sie „Bearbeitungs- & "
		"Löschverlauf“ im Nachrichtenmenü, um Versionen einzusehen.");
	} // Privacy (Ghost & Anti-Delete)

	if (wantPage(SparkSettingsPage::Appearance)) {
	beginSection(
		"Appearance & Interface Customization",
		"Внешний вид и кастомизация",
		"Darstellung & Anpassung");

	{
		const auto rowBox = makeRowBox(
			u"theme wallpaper studio color palette glass blur обои тема студия цвета фон"_q);
		const auto btn = ::Settings::AddButtonWithIcon(
			rowBox,
			Spark::TrValue(
				"Theme & Whole-App Wallpaper Studio...",
				"Студия тем и обоев всего окна...",
				"Design- & App-Hintergrund-Studio..."),
			st::settingsButton,
			{ &st::menuIconChangeColors });
		bindRowButton(btn);
		btn->setClickedCallback([=] {
			ShowThemeStudioBox(weakController.get(), weakContainer.get());
		});
	}

	{
		const auto rowBox = makeRowBox(
			u"font fonts typeface cyrillic ttf otf mono catalog шрифт шрифты кириллица каталог"_q);
		const auto btn = ::Settings::AddButtonWithIcon(
			rowBox,
			Spark::TrValue(
				"Font Manager & Cyrillic Catalog...",
				"Менеджер шрифтов и каталог кириллицы...",
				"Schriftarten-Manager & Kyrillisch-Katalog..."),
			st::settingsButton,
			{ &st::menuIconCustomize });
		bindRowButton(btn);
		btn->setClickedCallback([=] {
			ShowFontManagerBox(weakController.get(), weakContainer.get());
		});
	}

	{
		const auto rowBox = makeRowBox(
			u"reset safe theme contrast restore unreadable сбросить тему безопасная контраст"_q);
		const auto btn = ::Settings::AddButtonWithIcon(
			rowBox,
			Spark::TrValue(
				"Reset to Safe Theme (Ctrl+Alt+Shift+R)",
				"Сбросить тему к безопасной (Ctrl+Alt+Shift+R)",
				"Auf sicheres Design zurücksetzen (Strg+Alt+Umschalt+R)"),
			st::settingsButtonLight,
			{ &st::menuIconRestore });
		bindRowButton(btn);
		btn->setClickedCallback([=] {
			SurfaceTheme::resetToSafeTheme();
			ShowSparkToast(
				weakController.get(),
				weakContainer.get(),
				Spark::Tr(
					"Restored safe readable theme.",
					"Восстановлена безопасная читаемая тема.",
					"Sicheres lesbares Design wiederhergestellt."));
		});
	}

	{
		const auto rowBox = makeRowBox(u"bubble corner radius скругление углов reset"_q);
		rowBox->add(
			object_ptr<::Ui::FlatLabel>(
				rowBox,
				Spark::TrValue(
					"Message Bubble Corner Radius",
					"Скругление углов сообщений",
					"Eckenradius der Nachrichtenblasen"),
				st::settingsExperimentalTitle),
			st::settingsExperimentalTitlePadding);

		auto sliderWithLabel = ::Settings::MakeSliderWithLabel(
			rowBox,
			st::settingsScale,
			st::settingsScaleLabel,
			st::normalFont->spacew * 2,
			st::settingsScaleLabel.style.font->width(u"24 px"_q),
			true);
		rowBox->add(
			std::move(sliderWithLabel.widget),
			st::settingsBigScalePadding);
		const auto slider = sliderWithLabel.slider;
		const auto label = sliderWithLabel.label;
		constexpr auto kRadiusCount = (kMaxBubbleRadius - kMinBubbleRadius) + 1;

		const auto initialRadius = std::clamp(
			SparkSettings::bubbleCornerRadius(),
			kMinBubbleRadius,
			kMaxBubbleRadius);
		label->setText(u"%1 px"_q.arg(initialRadius));

		slider->setPseudoDiscrete(
			kRadiusCount,
			[](int index) { return kMinBubbleRadius + index; },
			initialRadius,
			[=](int radius) {
				label->setText(u"%1 px"_q.arg(radius));
			},
			[=](int radius) {
				label->setText(u"%1 px"_q.arg(radius));
				SparkSettings::setBubbleCornerRadius(radius);
			});

		mainChanges->events(
		) | rpl::filter([](const QString &key) {
			return key == u"bubbleCornerRadius"_q;
		}) | rpl::on_next([=] {
			if (slider->isChanging()) {
				return;
			}
			const auto radius = std::clamp(
				SparkSettings::bubbleCornerRadius(),
				kMinBubbleRadius,
				kMaxBubbleRadius);
			label->setText(u"%1 px"_q.arg(radius));
			slider->setValue(
				(radius - kMinBubbleRadius) / float64(kRadiusCount - 1));
		}, slider->lifetime());

		::Settings::AddButtonWithIcon(
			rowBox,
			Spark::TrValue(
				"Reset Bubble Radius to Default (17 px)",
				"Сбросить скругление по умолчанию (17 px)",
				"Blasenradius auf Standard zurücksetzen (17 px)"),
			st::settingsButtonLight,
			{ &st::menuIconRestore }
		)->setClickedCallback([] {
			SparkSettings::setBubbleCornerRadius(kDefaultBubbleRadius);
		});
	}

	addBoolToggle(
		Spark::TrValue(
			"Hide Stories Shelf",
			"Скрыть панель историй",
			"Story-Leiste ausblenden"),
		u"hideStoriesShelf"_q,
		&st::menuIconStoriesArchiveSection,
		[] { return SparkSettings::hideStoriesShelf(); },
		[](bool v) { SparkSettings::setHideStoriesShelf(v); });
	addBoolToggle(
		Spark::TrValue(
			"Hide Folder Unread Badges",
			"Скрыть счётчики на папках",
			"Ungelesen-Zähler in Ordnern ausblenden"),
		u"hideFolderUnreadBadges"_q,
		&st::menuIconMarkUnread,
		[] { return SparkSettings::hideFolderUnreadBadges(); },
		[](bool v) { SparkSettings::setHideFolderUnreadBadges(v); });
	addBoolToggle(
		Spark::TrValue(
			"Hide \"All Chats\" Folder Tab",
			"Скрыть вкладку «Все чаты»",
			"Tab „Alle Chats“ ausblenden"),
		u"hideAllChatsTab"_q,
		&st::menuIconChats,
		[] { return SparkSettings::hideAllChatsTab(); },
		[](bool v) { SparkSettings::setHideAllChatsTab(v); });
	addBoolToggle(
		Spark::TrValue(
			"Hide Sponsored Messages",
			"Скрыть рекламные сообщения",
			"Gesponserte Nachrichten ausblenden"),
		u"hideSponsoredMessages"_q,
		&st::menuIconBlock,
		[] { return SparkSettings::hideSponsoredMessages(); },
		[](bool v) { SparkSettings::setHideSponsoredMessages(v); });
	addBoolToggle(
		Spark::TrValue(
			"Hide Similar Channels",
			"Скрыть похожие каналы",
			"Ähnliche Kanäle ausblenden"),
		u"hideSimilarChannels"_q,
		&st::menuIconChannel,
		[] { return SparkSettings::hideSimilarChannels(); },
		[](bool v) { SparkSettings::setHideSimilarChannels(v); });
	addBoolToggle(
		Spark::TrValue(
			"Hide Message Reaction Pills",
			"Скрыть реакции под сообщениями",
			"Reaktionen unter Nachrichten ausblenden"),
		u"hideMessageReactions"_q,
		&st::menuIconReactions,
		[] { return SparkSettings::hideMessageReactions(); },
		[](bool v) { SparkSettings::setHideMessageReactions(v); });
	addBoolToggle(
		Spark::TrValue(
			"Center Chat Header Title",
			"Заголовок чата по центру",
			"Chat-Titel zentrieren"),
		u"centerChatTitle"_q,
		&st::menuIconCustomize,
		[] { return SparkSettings::centerChatTitle(); },
		[](bool v) { SparkSettings::setCenterChatTitle(v); });
	addBoolToggle(
		Spark::TrValue(
			"Show Peer ID, DC & Reg. Date in Profiles",
			"Показывать ID, DC и дату регистрации в профилях",
			"Peer-ID, DC & Registrierungsdatum in Profilen anzeigen"),
		u"showProfilePeerIdAndDc"_q,
		&st::menuIconInfo,
		[] { return SparkSettings::showProfilePeerIdAndDc(); },
		[](bool v) { SparkSettings::setShowProfilePeerIdAndDc(v); });
	addBoolToggle(
		Spark::TrValue(
			"Send Media Uncompressed by Default",
			"Отправлять медиа без сжатия по умолчанию",
			"Medien standardmäßig unkomprimiert senden"),
		u"sendMediaUncompressedByDefault"_q,
		&st::menuIconQualityHigh,
		[] { return SparkSettings::sendMediaUncompressedByDefault(); },
		[](bool v) { SparkSettings::setSendMediaUncompressedByDefault(v); });
	addBoolToggle(
		Spark::TrValue(
			"Confirm Before Sending Stickers & GIFs",
			"Подтверждать отправку стикеров и GIF",
			"Vor dem Senden von Stickern & GIFs bestätigen"),
		u"confirmStickerGifSend"_q,
		&st::menuIconStickers,
		[] { return SparkSettings::confirmStickerGifSend(); },
		[](bool v) { SparkSettings::setConfirmStickerGifSend(v); });

	{
		const auto localActionChanged = container->lifetime().make_state<
			rpl::event_stream<>
		>();
		auto actionLabel = rpl::single(rpl::empty) | rpl::then(
			rpl::merge(
				mainChanges->events() | rpl::to_empty,
				localActionChanged->events(),
				UiLangChanged())
		) | rpl::map([] {
			return DoubleClickActionLabel(PowerTools::doubleClickAction());
		}) | rpl::distinct_until_changed();

		const auto rowBox = makeRowBox(u"double click action двойной клик"_q);
		const auto button = ::Settings::AddButtonWithLabel(
			rowBox,
			Spark::TrValue(
				"Double-Click Message Action",
				"Действие при двойном клике на сообщение",
				"Doppelklick-Aktion für Nachrichten"),
			std::move(actionLabel),
			st::settingsButton,
			{ &st::menuIconSelect });
		bindRowButton(button);
		const auto menu = button->lifetime().make_state<
			base::unique_qptr<::Ui::PopupMenu>
		>();
		button->setClickedCallback([=] {
			*menu = base::make_unique_q<::Ui::PopupMenu>(
				button,
				st::popupMenuWithIcons);
			const auto current = PowerTools::doubleClickAction();
			for (const auto &option : kDoubleClickOptions) {
				const auto actionValue = option.action;
				const auto text = Spark::Tr(option.en, option.ru, option.de);
				(*menu)->addAction(
					text,
					[=] {
						PowerTools::setDoubleClickAction(actionValue);
						localActionChanged->fire({});
					},
					(actionValue == current) ? &st::menuIconMarkRead : nullptr);
			}
			(*menu)->popup(QCursor::pos());
		});
	}

	addBoolToggle(
		Spark::TrValue(
			"Top-Center Desktop Notifications",
			"Уведомления сверху по центру экрана",
			"Desktop-Benachrichtigungen oben mittig"),
		u"Power.TopCenterNotifications"_q,
		&st::menuIconNotifications,
		[] { return PowerTools::topCenterNotifications(); },
		[](bool v) { PowerTools::setTopCenterNotifications(v); },
		u"notifications уведомления"_q);
	addBoolToggle(
		Spark::TrValue(
			"Expanded Multi-Account Limit (up to 24)",
			"Расширенный лимит аккаунтов (до 24)",
			"Erweitertes Multi-Account-Limit (bis zu 24)"),
		u"Power.ExpandedAccountLimit"_q,
		&st::menuIconAddAccount,
		[] { return PowerTools::expandedAccountLimit(); },
		[](bool v) { PowerTools::setExpandedAccountLimit(v); },
		u"accounts limit аккаунты лимит 24"_q);
	addBoolToggle(
		Spark::TrValue(
			"Show Spark Quick HUD Strip (Sidebar Bottom)",
			"Показывать статус-панель Spark HUD (внизу сайдбара)",
			"Spark Quick-HUD-Leiste anzeigen (Seitenleiste unten)"),
		u"NextGen.QuickHud"_q,
		&st::menuIconCustomize,
		[] { return NextGen::showQuickHudStrip(); },
		[](bool v) { NextGen::setShowQuickHudStrip(v); },
		u"quick hud status strip sidebar панель статуса"_q);
	addBoolToggle(
		Spark::TrValue(
			"Quick Ghost & Streamer Toggles in Left Drawer",
			"Быстрые тумблеры Призрака и Стримера в боковом меню",
			"Schnellschalter für Geist & Streamer im Seitenmenü"),
		u"NextGen.DrawerQuickToggles"_q,
		&st::menuIconStealth,
		[] { return NextGen::showDrawerQuickToggles(); },
		[](bool v) { NextGen::setShowDrawerQuickToggles(v); },
		u"drawer quick toggles ghost streamer шторка тумблеры"_q);
	{
		const auto rowBox = makeRowBox(
			u"pinned peer context menu actions закреплённые пункты меню чата"_q);
		const auto btn = ::Settings::AddButtonWithIcon(
			rowBox,
			Spark::TrValue(
				"Configure Pinned Chat Menu Actions...",
				"Настроить закреплённые пункты ПКМ-меню чата...",
				"Angeheftete Chat-Menüeinträge konfigurieren..."),
			st::settingsButton,
			{ &st::menuIconManage });
		bindRowButton(btn);
		btn->setClickedCallback([=] {
			ShowPeerMenuPinsConfigBox(weakController.get(), weakContainer.get());
		});
	}

	if (controller == nullptr) {
		const auto localMaterialChanged = container->lifetime().make_state<
			rpl::event_stream<>
		>();
		auto materialLabel = rpl::single(rpl::empty) | rpl::then(
			rpl::merge(
				mainChanges->events() | rpl::to_empty,
				localMaterialChanged->events(),
				UiLangChanged())
		) | rpl::map([] {
			return BackdropMaterialLabel(
				MediaRadar::windowBackdropMaterial());
		}) | rpl::distinct_until_changed();

		const auto rowBox = makeRowBox(u"mica acrylic backdrop material фон окна"_q);
		const auto button = ::Settings::AddButtonWithLabel(
			rowBox,
			Spark::TrValue(
				"Windows 11 Backdrop Material",
				"Материал фона окна (Windows 11)",
				"Windows-11-Hintergrundmaterial"),
			std::move(materialLabel),
			st::settingsButton,
			{ &st::menuIconCustomize });
		bindRowButton(button);
		const auto menu = button->lifetime().make_state<
			base::unique_qptr<::Ui::PopupMenu>
		>();
		button->setClickedCallback([=] {
			*menu = base::make_unique_q<::Ui::PopupMenu>(
				button,
				st::popupMenuWithIcons);
			const auto current = MediaRadar::windowBackdropMaterial();
			for (const auto &option : kBackdropMaterialOptions) {
				const auto materialValue = option.value;
				const auto text = Spark::Tr(option.en, option.ru, option.de);
				(*menu)->addAction(
					text,
					[=] {
						MediaRadar::setWindowBackdropMaterial(materialValue);
						localMaterialChanged->fire({});
					},
					(materialValue == current)
						? &st::menuIconMarkRead
						: nullptr);
			}
			(*menu)->popup(QCursor::pos());
		});
	}

	if (controller != nullptr) {
		{
			const auto rowBox = makeRowBox(
				u"mica acrylic backdrop material monospace font шрифт фон окна"_q);
			const auto btn = ::Settings::AddButtonWithIcon(
				rowBox,
				Spark::TrValue(
					"Window Backdrop & Monospace Font...",
					"Фон окна и моноширинный шрифт…",
					"Fensterhintergrund & Monospace-Schrift…"),
				st::settingsButton,
				{ &st::menuIconFont });
			bindRowButton(btn);
			btn->setClickedCallback([=] {
				if (const auto strong = weakController.get()) {
					ShowAppearanceMaterialAndMonoBox(strong);
				}
			});
		}

		{
			const auto rowBox = makeRowBox(u"tile split 2-pane 2 окна панели"_q);
			const auto btn = ::Settings::AddButtonWithIcon(
				rowBox,
				Spark::TrValue(
					"Tile Chat Windows (2-Pane Split)",
					"Разместить окна чатов (2 панели)",
					"Chat-Fenster kacheln (2 Bereiche)"),
				st::settingsButton,
				{ &st::menuIconNewWindow });
			bindRowButton(btn);
			btn->setClickedCallback([=] {
				if (const auto strong = weakController.get()) {
					TileSparkWindows(strong, 2);
				}
			});
		}

		{
			const auto rowBox = makeRowBox(u"tile split 3-pane 3 окна панели"_q);
			const auto btn = ::Settings::AddButtonWithIcon(
				rowBox,
				Spark::TrValue(
					"Tile Chat Windows (3-Pane Split)",
					"Разместить окна чатов (3 панели)",
					"Chat-Fenster kacheln (3 Bereiche)"),
				st::settingsButton,
				{ &st::menuIconNewWindow });
			bindRowButton(btn);
			btn->setClickedCallback([=] {
				if (const auto strong = weakController.get()) {
					TileSparkWindows(strong, 3);
				}
			});
		}
	}

	endSectionDivider(
		"Customize chat geometry, folders, profile diagnostics, "
		"notifications, and composer behavior across all windows.",
		"Настройка геометрии чатов, папок, диагностики профилей, "
		"уведомлений и поведения поля ввода во всех окнах.",
		"Passen Sie Chat-Geometrie, Ordner, Profildiagnose, "
		"Benachrichtigungen und Eingabeverhalten fensterübergreifend an.");
	} // Appearance

	if (wantPage(SparkSettingsPage::Premium)) {
	beginSection(
		"Local Telegram Premium",
		"Локальный Telegram Premium",
		"Lokales Telegram Premium");

	addBoolToggle(
		Spark::TrValue(
			"Local Telegram Premium (Badge, Emoji Status & Profile Colors)",
			"Локальный Telegram Premium (значок, эмодзи-статус и цвета)",
			"Lokales Telegram Premium (Abzeichen, Emoji-Status & Farben)"),
		u"Power.LocalPremiumBadge"_q,
		&st::menuIconPremium,
		[] { return PowerTools::localPremiumBadge(); },
		[](bool v) { PowerTools::setLocalPremiumBadge(v); },
		u"premium badge star emoji status profile colors премиум звезда статус цвета"_q);

	if (controller != nullptr) {
		{
			const auto rowBox = makeRowBox(
				u"choose local emoji status эмодзи статус премиум"_q);
			const auto btn = ::Settings::AddButtonWithIcon(
				rowBox,
				Spark::TrValue(
					"Choose Local Emoji Status...",
					"Выбрать локальный эмодзи-статус...",
					"Lokalen Emoji-Status wählen..."),
				st::settingsButton,
				{ &st::menuIconStickers });
			bindRowButton(btn);
			const auto statusPanel = btn->lifetime().make_state<
				Info::Profile::EmojiStatusPanel
			>();
			btn->setClickedCallback([=] {
				if (const auto strong = weakController.get()) {
					if (!PowerTools::localPremiumBadge()) {
						PowerTools::setLocalPremiumBadge(true);
					}
					statusPanel->show(strong, btn);
				}
			});
		}

		const auto rowBox = makeRowBox(
			u"profile colors banner emoji edit peer color цвета профиля баннер эмодзи"_q);
		const auto btn = ::Settings::AddButtonWithIcon(
			rowBox,
			Spark::TrValue(
				"Customize Profile Colors & Banner Emoji...",
				"Настроить цвета профиля и эмодзи баннера...",
				"Profilfarben & Banner-Emoji anpassen..."),
			st::settingsButton,
			{ &st::menuIconChangeColors });
		bindRowButton(btn);
		btn->setClickedCallback([=] {
			if (const auto strong = weakController.get()) {
				strong->show(Box(
					EditPeerColorBox,
					strong,
					strong->session().user(),
					std::shared_ptr<::Ui::ChatStyle>(),
					std::shared_ptr<::Ui::ChatTheme>(),
					PeerColorTab::Profile));
			}
		});
	}

	{
		const auto iconPresetLabel = [](AppIconPreset p) -> QString {
			switch (p) {
			case AppIconPreset::ClassicSpark:
				return Spark::Tr("Classic Spark", "Классика Spark", "Klassik Spark");
			case AppIconPreset::CyberNeon:
				return Spark::Tr("Cyber Neon", "Кибер-неон", "Cyber-Neon");
			case AppIconPreset::GoldPrestige:
				return Spark::Tr("Gold Prestige", "Золотой Престиж", "Gold Prestige");
			case AppIconPreset::Obsidian:
				return Spark::Tr("Obsidian", "Обсидиан", "Obsidian");
			case AppIconPreset::StealthGray:
				return Spark::Tr("Stealth Gray", "Скрытный серый", "Stealth-Grau");
			default:
				return Spark::Tr("Default", "По умолчанию", "Standard");
			}
		};
		auto currentIconLabel = rpl::single(rpl::empty) | rpl::then(
			rpl::merge(
				mainChanges->events() | rpl::filter([](const QString &k) {
					return k == u"LocalPremium.AppIcon"_q || k == u"LocalPremium.Changed"_q;
				}) | rpl::to_empty,
				UiLangChanged())
		) | rpl::map([iconPresetLabel] {
			return iconPresetLabel(LocalPremium::appIconPreset());
		}) | rpl::distinct_until_changed();

		const auto rowBox = makeRowBox(
			u"custom app icon taskbar tray preset иконка приложения трей"_q);
		const auto btn = ::Settings::AddButtonWithLabel(
			rowBox,
			Spark::TrValue(
				"Custom App & Taskbar Icon",
				"Кастомная иконка приложения и трея",
				"Eigenes App- & Taskleisten-Symbol"),
			std::move(currentIconLabel),
			st::settingsButton,
			{ &st::menuIconCustomize });
		bindRowButton(btn);
		btn->setClickedCallback([=] {
			ShowSparkLayerBox(
				weakController.get(),
				weakContainer.get(),
				Box([=](not_null<::Ui::GenericBox*> box) {
					const auto presets = std::vector<AppIconPreset>{
						AppIconPreset::Default,
						AppIconPreset::ClassicSpark,
						AppIconPreset::Obsidian,
						AppIconPreset::StealthGray,
					};
					std::vector<QString> labels;
					int initIdx = 0;
					const auto cur = LocalPremium::appIconPreset();
					for (int i = 0; i < int(presets.size()); ++i) {
						labels.push_back(iconPresetLabel(presets[i]));
						if (presets[i] == cur) {
							initIdx = i;
						}
					}
					::SingleChoiceBox(box, {
						.title = Spark::TrValue(
							"Choose App Icon",
							"Выберите иконку приложения",
							"App-Symbol wählen"),
						.options = labels,
						.initialSelection = initIdx,
						.callback = [=](int idx) {
							if (idx >= 0 && idx < int(presets.size())) {
								LocalPremium::setAppIconPreset(presets[idx]);
								ShowSparkToast(
									weakController.get(),
									weakContainer.get(),
									Spark::Tr(
										"App icon switched to: %1",
										"Иконка приложения изменена: %1",
										"App-Symbol gewechselt zu: %1")
										.arg(iconPresetLabel(presets[idx])));
							}
						},
					});
				}));
		});
	}

	addBoolToggle(
		Spark::TrValue(
			"Auto-Detect Activity Status from Active Window (Coding / Gaming / OBS)",
			"Авто-статус по активному окну Windows (Код / Игры / OBS)",
			"Aktivitätsstatus automatisch vom aktiven Fenster erkennen"),
		u"LocalPremium.AutoStatus"_q,
		&st::menuIconWhenOnline,
		[] { return LocalPremium::autoStatusByAppEnabled(); },
		[](bool v) { LocalPremium::setAutoStatusByAppEnabled(v); },
		u"auto status rich presence active window coding gaming obs автостатус"_q);

	endSectionDivider(
		"Shows a local Premium badge, unlocks native A-> voice & round-video "
		"inline transcription via local Whisper, per-chat local wallpapers "
		"(in chat menu), custom app icons, profile colors, and animated Emoji Status.",
		"Показывает локальный значок Premium, включает локальную расшифровку "
		"Whisper по кнопке A-> прямо в пузыре голосовых и кружков, локальные обои "
		"для каждого чата, выбор иконки приложения, цвета профиля и эмодзи-статус.",
		"Zeigt lokales Premium-Abzeichen, schaltet lokale Whisper-Transkription "
		"über die native A->-Taste, lokale Chat-Hintergründe, eigene App-Symbole, "
		"Profilfarben und animierten Emoji-Status frei.");
	} // Premium

	if (wantPage(SparkSettingsPage::Appearance)) {
	beginSection(
		"Main Drawer Menu Items",
		"Пункты бокового меню",
		"Seitenmenü-Einträge");

	addBoolToggle(
		Spark::TrValue(
			"Hide \"My Profile\"",
			"Скрыть «Мой профиль»",
			"„Mein Profil“ ausblenden"),
		u"Power.HideDrawerMyProfile"_q,
		&st::menuIconProfile,
		[] { return PowerTools::hideDrawerMyProfile(); },
		[](bool v) { PowerTools::setHideDrawerMyProfile(v); });
	addBoolToggle(
		Spark::TrValue(
			"Hide \"New Group\"",
			"Скрыть «Создать группу»",
			"„Neue Gruppe“ ausblenden"),
		u"Power.HideDrawerNewGroup"_q,
		&st::menuIconGroups,
		[] { return PowerTools::hideDrawerNewGroup(); },
		[](bool v) { PowerTools::setHideDrawerNewGroup(v); });
	addBoolToggle(
		Spark::TrValue(
			"Hide \"New Channel\"",
			"Скрыть «Создать канал»",
			"„Neuer Kanal“ ausblenden"),
		u"Power.HideDrawerNewChannel"_q,
		&st::menuIconChannel,
		[] { return PowerTools::hideDrawerNewChannel(); },
		[](bool v) { PowerTools::setHideDrawerNewChannel(v); });
	addBoolToggle(
		Spark::TrValue(
			"Hide \"Contacts\"",
			"Скрыть «Контакты»",
			"„Kontakte“ ausblenden"),
		u"Power.HideDrawerContacts"_q,
		&st::menuIconUserShow,
		[] { return PowerTools::hideDrawerContacts(); },
		[](bool v) { PowerTools::setHideDrawerContacts(v); });
	addBoolToggle(
		Spark::TrValue(
			"Hide \"Calls\"",
			"Скрыть «Звонки»",
			"„Anrufe“ ausblenden"),
		u"Power.HideDrawerCalls"_q,
		&st::menuIconPhone,
		[] { return PowerTools::hideDrawerCalls(); },
		[](bool v) { PowerTools::setHideDrawerCalls(v); });
	addBoolToggle(
		Spark::TrValue(
			"Hide \"Saved Messages\"",
			"Скрыть «Избранное»",
			"„Gespeichertes“ ausblenden"),
		u"Power.HideDrawerSavedMessages"_q,
		&st::menuIconSavedMessages,
		[] { return PowerTools::hideDrawerSavedMessages(); },
		[](bool v) { PowerTools::setHideDrawerSavedMessages(v); });
	addBoolToggle(
		Spark::TrValue(
			"Hide \"Night Mode\"",
			"Скрыть «Ночной режим»",
			"„Nachtmodus“ ausblenden"),
		u"Power.HideDrawerNightMode"_q,
		&st::menuIconNightMode,
		[] { return PowerTools::hideDrawerNightMode(); },
		[](bool v) { PowerTools::setHideDrawerNightMode(v); });

	endSectionDivider(
		"Hide selected entries from the left navigation drawer.",
		"Скрывает выбранные пункты из левого бокового меню.",
		"Blendet ausgewählte Einträge im linken Seitenmenü aus.");
	} // Appearance (Drawer Items)

	if (wantPage(SparkSettingsPage::Privacy)) {
	beginSection(
		"Privacy & Streamer Mode",
		"Приватность и режим стримера",
		"Datenschutz & Streamer-Modus");

	addBoolToggle(
		Spark::TrValue(
			"Streamer Mode (Ctrl+Shift+H)",
			"Режим стримера (Ctrl+Shift+H)",
			"Streamer-Modus (Strg+Umschalt+H)"),
		u"streamerMode"_q,
		&st::menuIconStartStream,
		[] { return SparkSettings::streamerMode(); },
		[=](bool active) {
			SparkSettings::setStreamerMode(active);
			if (active) {
				AntiDeleteController::instance().purgeAll();
				if (effectiveAccountId != 0 && hasHost(effectiveAccountId)) {
					host(effectiveAccountId).clearDeletedBadges();
				} else {
					host().clearDeletedBadges();
				}
			}
			privacyModeChanged(active);
		},
		u"streamer cover privacy режим стримера"_q);
	addBoolToggle(
		Spark::TrValue(
			"Strip Tracking Parameters from URLs",
			"Удалять параметры отслеживания из ссылок",
			"Tracking-Parameter aus URLs entfernen"),
		u"sanitizeUrls"_q,
		&st::menuIconLink,
		[] { return SparkSettings::sanitizeUrls(); },
		[](bool v) { SparkSettings::setSanitizeUrls(v); },
		u"url sanitize tracking utm ссылки"_q);
	addBoolToggle(
		Spark::TrValue(
			"Strip Zero-Width Watermarks",
			"Удалять невидимые водяные знаки",
			"Unsichtbare Wasserzeichen entfernen"),
		u"stripZeroWidthWatermarks"_q,
		&st::menuIconClear,
		[] { return SparkSettings::stripZeroWidthWatermarks(); },
		[](bool v) { SparkSettings::setStripZeroWidthWatermarks(v); },
		u"zero width watermarks невидимые знаки"_q);
	addBoolToggle(
		Spark::TrValue(
			"Selective Streamer Sidebar Blur (Alt to Peek)",
			"Умное размытие списка чатов (Alt для просмотра)",
			"Selektive Streamer-Seitenleistenunschärfe (Alt zum Ansehen)"),
		u"NextGen.SelectiveBlur"_q,
		&st::menuIconStealth,
		[] { return NextGen::selectiveStreamerBlur(); },
		[](bool v) { NextGen::setSelectiveStreamerBlur(v); },
		u"selective streamer blur sidebar alt peek размытие чатов"_q);
	addBoolToggle(
		Spark::TrValue(
			"Auto-Detect OBS / Streaming Software",
			"Автоопределение OBS и программ стриминга",
			"OBS / Streaming-Software automatisch erkennen"),
		u"NextGen.AutoDetectStream"_q,
		&st::menuIconStartStream,
		[] { return NextGen::autoDetectStreamingApps(); },
		[](bool v) { NextGen::setAutoDetectStreamingApps(v); },
		u"obs streamlabs xsplit bandicam streaming auto detect стрим"_q);
	addBoolToggle(
		Spark::TrValue(
			"Blur Media Previews in Chat During Streamer Blur",
			"Размывать медиа в открытом чате при режиме стримера",
			"Medienvorschau im Chat im Streamer-Modus weichzeichnen"),
		u"NextGen.StreamerBlurChatMedia"_q,
		&st::menuIconPhoto,
		[] { return NextGen::streamerBlurChatMedia(); },
		[](bool v) { NextGen::setStreamerBlurChatMedia(v); },
		u"streamer blur chat media размытие медиа"_q);
	addBoolToggle(
		Spark::TrValue(
			"Link X-Ray (Homograph & Punycode Shield)",
			"Рентген ссылок (защита от омографов и Punycode)",
			"Link-Röntgen (Homograph- & Punycode-Schutz)"),
		u"NextGen.LinkXray"_q,
		&st::menuIconLink,
		[] { return NextGen::linkXrayEnabled(); },
		[](bool v) { NextGen::setLinkXrayEnabled(v); },
		u"link xray punycode homograph spoof shield ссылки омографы"_q);
	addBoolToggle(
		Spark::TrValue(
			"Strip EXIF/GPS Metadata on Send",
			"Удалять EXIF/GPS-метаданные при отправке",
			"EXIF-/GPS-Metadaten beim Senden entfernen"),
		u"NextGen.StripMetadata"_q,
		&st::menuIconDelete,
		[] { return NextGen::stripOutgoingMetadata(); },
		[](bool v) { NextGen::setStripOutgoingMetadata(v); },
		u"exif gps metadata scrubber strip метаданные"_q);
	addBoolToggle(
		Spark::TrValue(
			"Log Peer Name & @username Changes",
			"Журнал смены имён и @username собеседников",
			"Namens- & @username-Änderungen protokollieren"),
		u"NextGen.PeerIdentityLog"_q,
		&st::menuIconRestore,
		[] { return NextGen::peerIdentityLogEnabled(); },
		[](bool v) { NextGen::setPeerIdentityLogEnabled(v); },
		u"peer identity history name username log история имён"_q);

	endSectionDivider(
		"Streamer mode masks phone numbers & IDs, covers sensitive "
		"chat surfaces, and suspends local archive access. Press "
		"Ctrl+Shift+H at any time to toggle.",
		"Режим стримера скрывает номера телефонов и ID, закрывает "
		"конфиденциальные области чатов и приостанавливает доступ к "
		"локальному архиву. Нажмите Ctrl+Shift+H в любой момент для "
		"переключения.",
		"Der Streamer-Modus verbirgt Telefonnummern & IDs, verdeckt "
		"sensible Chat-Bereiche und sperrt den Zugriff auf das lokale "
		"Archiv. Zum Umschalten jederzeit Strg+Umschalt+H drücken.");

	beginSection(
		"Content & Moderation",
		"Контент и модерация",
		"Inhalte & Moderation");

	addBoolToggle(
		Spark::TrValue(
			"Allow Local Copy & Save in Protected Chats",
			"Разрешить локальное копирование и сохранение в защищённых чатах",
			"Lokales Kopieren & Speichern in geschützten Chats erlauben"),
		u"Power.AllowLocalCopyInProtectedChats"_q,
		&st::menuIconCopy,
		[] { return PowerTools::allowLocalCopyInProtectedChats(); },
		[](bool v) { PowerTools::setAllowLocalCopyInProtectedChats(v); },
		u"copy save protected chats защищённые чаты"_q);
	addBoolToggle(
		Spark::TrValue(
			"Local Sender Shadowban",
			"Локальный теневой бан отправителей",
			"Lokaler Shadowban für Absender"),
		u"Power.ShadowbanEnabled"_q,
		&st::menuIconUserHide,
		[] { return PowerTools::shadowbanEnabled(); },
		[](bool v) { PowerTools::setShadowbanEnabled(v); },
		u"shadowban теневой бан"_q);
	addBoolToggle(
		Spark::TrValue(
			"Local Keyword / Regex Spam Filter",
			"Локальный спам-фильтр по словам и RegEx",
			"Lokaler Stichwort-/Regex-Spamfilter"),
		u"Power.SpamFilterEnabled"_q,
		&st::menuIconAntispam,
		[] { return PowerTools::spamFilterEnabled(); },
		[](bool v) { PowerTools::setSpamFilterEnabled(v); },
		u"spam regex filter спам фильтр"_q);

	if (controller != nullptr) {
		{
			const auto rowBox = makeRowBox(u"shadowban spam rules фильтры бан"_q);
			const auto btn = ::Settings::AddButtonWithIcon(
				rowBox,
				Spark::TrValue(
					"Manage Shadowbans & Spam Rules...",
					"Управление теневыми банами и спам-фильтром…",
					"Shadowbans & Spam-Regeln verwalten…"),
				st::settingsButton,
				{ &st::menuIconManage });
			bindRowButton(btn);
			btn->setClickedCallback([=] {
				if (const auto strong = weakController.get()) {
					ShowSpamAndShadowbanBox(strong);
				}
			});
		}

		auto deviceModelLabel = rpl::single(
			Core::App().settings().deviceModel()
		) | rpl::then(
			Core::App().settings().deviceModelChanges()
		) | rpl::distinct_until_changed();

		{
			const auto rowBox = makeRowBox(u"device model session имя устройства"_q);
			const auto btn = ::Settings::AddButtonWithLabel(
				rowBox,
				Spark::TrValue(
					"Session Device Name",
					"Имя устройства сессии",
					"Gerätename der Sitzung"),
				std::move(deviceModelLabel),
				st::settingsButton,
				{ &st::menuIconDevices });
			bindRowButton(btn);
			btn->setClickedCallback([=] {
				if (const auto strong = weakController.get()) {
					ShowDeviceModelBox(strong);
				}
			});
		}
	}

	endSectionDivider(
		"Control local protected-chat saving, sender shadowbans, "
		"keyword/regex spam hiding, and the device name reported for "
		"this session.",
		"Управление локальным сохранением из защищённых чатов, теневым "
		"баном отправителей, скрытием спама по словам/RegEx и именем "
		"устройства этой сессии.",
		"Steuert lokales Speichern aus geschützten Chats, "
		"Absender-Shadowbans, Stichwort-/Regex-Spamfilterung und den "
		"gemeldeten Gerätenamen dieser Sitzung.");
	} // Privacy & Moderation

	if (wantPage(SparkSettingsPage::Media)) {
	beginSection(
		"Radar & Downloads",
		"Радар и загрузки",
		"Radar & Downloads");

	addBoolToggle(
		Spark::TrValue(
			"Mention & Keyword Radar",
			"Радар упоминаний и ключевых слов",
			"Erwähnungs- & Stichwort-Radar"),
		u"mediaRadar"_q,
		&st::menuIconNotifications,
		[] { return MediaRadar::radarEnabled(); },
		[](bool v) { MediaRadar::setRadarEnabled(v); });
	addBoolToggle(
		Spark::TrValue(
			"Track @Mentions Automatically",
			"Автоматически отслеживать @упоминания",
			"@Erwähnungen automatisch verfolgen"),
		u"mediaRadar"_q,
		&st::menuIconUsername,
		[] { return MediaRadar::radarTrackMentions(); },
		[](bool v) { MediaRadar::setRadarTrackMentions(v); });
	addBoolToggle(
		Spark::TrValue(
			"Live Radar Toast Alerts",
			"Всплывающие уведомления радара",
			"Live-Popup-Benachrichtigungen für Radar"),
		u"mediaRadar"_q,
		&st::menuIconChatBubble,
		[] { return MediaRadar::radarToastEnabled(); },
		[](bool v) { MediaRadar::setRadarToastEnabled(v); });

	if (controller != nullptr) {
		const auto rowBox = makeRowBox(u"radar feed mentions лента радара"_q);
		const auto btn = ::Settings::AddButtonWithIcon(
			rowBox,
			Spark::TrValue(
				"Open Mention & Keyword Radar Feed...",
				"Открыть ленту радара упоминаний…",
				"Erwähnungs- & Stichwort-Radar öffnen…"),
			st::settingsButton,
			{ &st::menuIconSearch });
		bindRowButton(btn);
		btn->setClickedCallback([=] {
			if (const auto strong = weakController.get()) {
				ShowRadarFeedBox(strong);
			}
		});
	}

	{
		const auto localPresetChanged = container->lifetime().make_state<
			rpl::event_stream<>
		>();
		auto presetLabel = rpl::single(rpl::empty) | rpl::then(
			rpl::merge(
				mainChanges->events() | rpl::to_empty,
				localPresetChanged->events(),
				UiLangChanged())
		) | rpl::map([] {
			return DownloadPresetLabel(MediaRadar::downloadSpeedPreset());
		}) | rpl::distinct_until_changed();

		const auto rowBox = makeRowBox(u"download speed turbo parallel потоки загрузки"_q);
		const auto button = ::Settings::AddButtonWithLabel(
			rowBox,
			Spark::TrValue(
				"Parallel Download Concurrency",
				"Потоки параллельной загрузки",
				"Parallele Download-Verbindungen"),
			std::move(presetLabel),
			st::settingsButton,
			{ &st::menuIconDownload });
		bindRowButton(button);
		const auto menu = button->lifetime().make_state<
			base::unique_qptr<::Ui::PopupMenu>
		>();
		button->setClickedCallback([=] {
			*menu = base::make_unique_q<::Ui::PopupMenu>(
				button,
				st::popupMenuWithIcons);
			const auto current = MediaRadar::downloadSpeedPreset();
			for (const auto &option : kDownloadPresetOptions) {
				const auto presetValue = option.value;
				const auto text = Spark::Tr(option.en, option.ru, option.de);
				(*menu)->addAction(
					text,
					[=] {
						MediaRadar::setDownloadSpeedPreset(presetValue);
						localPresetChanged->fire({});
					},
					(presetValue == current)
						? &st::menuIconMarkRead
						: nullptr);
			}
			(*menu)->popup(QCursor::pos());
		});
	}

	endSectionDivider(
		"Increases local MTProto media session ramp-up "
		"(128 KB CDN-verified chunks). Server-side bandwidth limits "
		"still apply.",
		"Ускоряет разгон локальных MTProto-сессий для медиа "
		"(блоки по 128 КБ с проверкой CDN). Ограничения скорости на "
		"стороне сервера сохраняются.",
		"Erhöht den Anlauf lokaler MTProto-Mediensitzungen "
		"(128-KB-CDN-Blöcke). Serverseitige Bandbreitenlimits gelten "
		"weiterhin.");
	} // Media (Radar & Downloads)

	if (wantPage(SparkSettingsPage::Ai)) {
	beginSection(
		"Local AI & Models",
		"Локальный ИИ и модели",
		"Lokale KI & Modelle");

	const auto llmStatus = container->lifetime().make_state<
		rpl::variable<ModelStatusInfo>
	>(MakeInitialModelStatus(SparkSettings::llmModelPath()));
	const auto whisperStatus = container->lifetime().make_state<
		rpl::variable<ModelStatusInfo>
	>(MakeInitialModelStatus(SparkSettings::whisperModelPath()));
	const auto embeddingStatus = container->lifetime().make_state<
		rpl::variable<ModelStatusInfo>
	>(MakeInitialModelStatus(SparkSettings::embeddingModelPath()));

	const auto reactiveModelStatus = [](
			rpl::variable<ModelStatusInfo> *var) {
		return rpl::single(rpl::empty) | rpl::then(
			rpl::merge(
				var->changes() | rpl::to_empty,
				UiLangChanged())
		) | rpl::map([var] {
			return FormatModelStatus(var->current());
		}) | rpl::distinct_until_changed();
	};

	const auto refreshAllModelStatusesAsync = [=] {
		const auto llmPath = SparkSettings::llmModelPath();
		const auto whisperPath = SparkSettings::whisperModelPath();
		const auto embPath = SparkSettings::embeddingModelPath();
		crl::async([weakContainer, llmStatus, whisperStatus, embeddingStatus, llmPath, whisperPath, embPath] {
			auto llmInfo = ComputeModelStatusOnWorker(
				llmPath,
				LlamaEngine::instance().ready(),
				LlamaEngine::instance().loadedModelPath());
			auto whisperInfo = ComputeModelStatusOnWorker(
				whisperPath,
				WhisperEngine::instance().ready(),
				WhisperEngine::instance().loadedModelPath());
			auto embInfo = ComputeModelStatusOnWorker(
				embPath,
				EmbeddingEngine::instance().ready(),
				EmbeddingEngine::instance().loadedModelPath());
			crl::on_main(weakContainer, [
					llmStatus,
					whisperStatus,
					embeddingStatus,
					llmInfo = std::move(llmInfo),
					whisperInfo = std::move(whisperInfo),
					embInfo = std::move(embInfo)] {
				*llmStatus = llmInfo;
				*whisperStatus = whisperInfo;
				*embeddingStatus = embInfo;
			});
		});
	};
	refreshAllModelStatusesAsync();

	const auto reloadLlmAsync = [=](const QString &path, bool showToastOnDone) {
		const auto fileName = path.isEmpty()
			? Spark::Tr("LLM model", "LLM-модель", "LLM-Modell")
			: QFileInfo(path).fileName();
		*llmStatus = ModelStatusInfo{ ModelStatusInfo::State::Loading, fileName };
		crl::async([weakContainer, weakController, llmStatus, path, fileName, showToastOnDone] {
			LlamaEngine::instance().unload();
			const auto ok = !path.isEmpty()
				&& QFileInfo::exists(path)
				&& LlamaEngine::instance().loadModel(path);
			auto status = ComputeModelStatusOnWorker(
				path,
				LlamaEngine::instance().ready(),
				LlamaEngine::instance().loadedModelPath());
			crl::on_main(weakContainer, [
					weakContainer,
					weakController,
					llmStatus,
					ok,
					fileName,
					showToastOnDone,
					status = std::move(status)] {
				*llmStatus = status;
				if (showToastOnDone) {
					ShowSparkToast(
						weakController.get(),
						weakContainer.get(),
						ok
							? Spark::Tr(
								"Loaded LLM model: %1",
								"Загружена LLM-модель: %1",
								"LLM-Modell geladen: %1").arg(fileName)
							: Spark::Tr(
								"Saved LLM path (%1)",
								"Сохранён путь к LLM (%1)",
								"LLM-Pfad gespeichert (%1)").arg(
									FormatModelStatus(status)));
				}
			});
		});
	};

	const auto reloadWhisperAsync = [=](
			const QString &path,
			bool showToastOnDone) {
		const auto fileName = path.isEmpty()
			? Spark::Tr("Whisper model", "Модель Whisper", "Whisper-Modell")
			: QFileInfo(path).fileName();
		*whisperStatus = ModelStatusInfo{ ModelStatusInfo::State::Loading, fileName };
		crl::async([weakContainer, weakController, whisperStatus, path, fileName, showToastOnDone] {
			WhisperEngine::instance().unload();
			const auto ok = !path.isEmpty()
				&& QFileInfo::exists(path)
				&& WhisperEngine::instance().loadModel(path);
			auto status = ComputeModelStatusOnWorker(
				path,
				WhisperEngine::instance().ready(),
				WhisperEngine::instance().loadedModelPath());
			crl::on_main(weakContainer, [
					weakContainer,
					weakController,
					whisperStatus,
					ok,
					fileName,
					showToastOnDone,
					status = std::move(status)] {
				*whisperStatus = status;
				if (showToastOnDone) {
					ShowSparkToast(
						weakController.get(),
						weakContainer.get(),
						ok
							? Spark::Tr(
								"Loaded Whisper model: %1",
								"Загружена модель Whisper: %1",
								"Whisper-Modell geladen: %1").arg(fileName)
							: Spark::Tr(
								"Saved Whisper path (%1)",
								"Сохранён путь к Whisper (%1)",
								"Whisper-Pfad gespeichert (%1)").arg(
									FormatModelStatus(status)));
				}
			});
		});
	};

	const auto reloadEmbeddingAsync = [=](
			const QString &path,
			bool showToastOnDone) {
		const auto fileName = path.isEmpty()
			? Spark::Tr(
				"Embedding model",
				"Модель эмбеддингов",
				"Embedding-Modell")
			: QFileInfo(path).fileName();
		*embeddingStatus = ModelStatusInfo{ ModelStatusInfo::State::Loading, fileName };
		crl::async([weakContainer, weakController, embeddingStatus, path, fileName, showToastOnDone] {
			EmbeddingEngine::instance().unload();
			const auto ok = !path.isEmpty()
				&& QFileInfo::exists(path)
				&& EmbeddingEngine::instance().loadModel(path);
			auto status = ComputeModelStatusOnWorker(
				path,
				EmbeddingEngine::instance().ready(),
				EmbeddingEngine::instance().loadedModelPath());
			crl::on_main(weakContainer, [
					weakContainer,
					weakController,
					embeddingStatus,
					ok,
					fileName,
					showToastOnDone,
					status = std::move(status)] {
				*embeddingStatus = status;
				if (showToastOnDone) {
					ShowSparkToast(
						weakController.get(),
						weakContainer.get(),
						ok
							? Spark::Tr(
								"Loaded ONNX embeddings: %1",
								"Загружены ONNX-эмбеддинги: %1",
								"ONNX-Embeddings geladen: %1").arg(fileName)
							: Spark::Tr(
								"Saved embeddings path (%1)",
								"Сохранён путь к эмбеддингам (%1)",
								"Embedding-Pfad gespeichert (%1)").arg(
									FormatModelStatus(status)));
				}
			});
		});
	};

	{
		const auto rowBox = makeRowBox(u"llm model gguf qwen модель"_q);
		const auto btn = ::Settings::AddButtonWithLabel(
			rowBox,
			Spark::TrValue(
				"LLM Model (GGUF)",
				"LLM-модель (GGUF)",
				"LLM-Modell (GGUF)"),
			reactiveModelStatus(llmStatus),
			st::settingsButton,
			{ &st::menuIconBot });
		bindRowButton(btn);
		btn->setClickedCallback([=] {
			PrepareModelDialogStartDir(SparkSettings::llmModelPath());
			::FileDialog::GetOpenPath(
				QPointer<QWidget>(container.get()),
				Spark::Tr(
					"Choose Local GGUF Language Model",
					"Выберите локальную языковую модель GGUF",
					"Lokales GGUF-Sprachmodell wählen"),
				Spark::Tr(
					"GGUF Models (*.gguf);;All Files (*.*)",
					"Модели GGUF (*.gguf);;Все файлы (*.*)",
					"GGUF-Modelle (*.gguf);;Alle Dateien (*.*)"),
				crl::guard(container.get(), [=](::FileDialog::OpenResult &&result) {
					if (result.paths.isEmpty() || result.paths.front().isEmpty()) {
						return;
					}
					const auto chosen = result.paths.front();
					SparkSettings::setLlmModelPath(chosen);
					reloadLlmAsync(chosen, true);
				}));
		});
	}

	{
		const auto rowBox = makeRowBox(u"whisper voice model bin голос расшифровка"_q);
		const auto btn = ::Settings::AddButtonWithLabel(
			rowBox,
			Spark::TrValue(
				"Whisper Voice Model (BIN)",
				"Голосовая модель Whisper (BIN)",
				"Whisper-Sprachmodell (BIN)"),
			reactiveModelStatus(whisperStatus),
			st::settingsButton,
			{ &st::menuIconUnmute });
		bindRowButton(btn);
		btn->setClickedCallback([=] {
			PrepareModelDialogStartDir(SparkSettings::whisperModelPath());
			::FileDialog::GetOpenPath(
				QPointer<QWidget>(container.get()),
				Spark::Tr(
					"Choose Local Whisper Model",
					"Выберите локальную модель Whisper",
					"Lokales Whisper-Modell wählen"),
				Spark::Tr(
					"Whisper Models (*.bin);;All Files (*.*)",
					"Модели Whisper (*.bin);;Все файлы (*.*)",
					"Whisper-Modelle (*.bin);;Alle Dateien (*.*)"),
				crl::guard(container.get(), [=](::FileDialog::OpenResult &&result) {
					if (result.paths.isEmpty() || result.paths.front().isEmpty()) {
						return;
					}
					const auto chosen = result.paths.front();
					SparkSettings::setWhisperModelPath(chosen);
					reloadWhisperAsync(chosen, true);
				}));
		});
	}

	{
		const auto rowBox = makeRowBox(u"embeddings onnx e5 эмбеддинги"_q);
		const auto btn = ::Settings::AddButtonWithLabel(
			rowBox,
			Spark::TrValue(
				"Embeddings Model (ONNX)",
				"Модель эмбеддингов (ONNX)",
				"Embedding-Modell (ONNX)"),
			reactiveModelStatus(embeddingStatus),
			st::settingsButton,
			{ &st::menuIconSearch });
		bindRowButton(btn);
		btn->setClickedCallback([=] {
			PrepareModelDialogStartDir(SparkSettings::embeddingModelPath());
			::FileDialog::GetOpenPath(
				QPointer<QWidget>(container.get()),
				Spark::Tr(
					"Choose Local ONNX Embeddings Model",
					"Выберите локальную модель эмбеддингов ONNX",
					"Lokales ONNX-Embedding-Modell wählen"),
				Spark::Tr(
					"ONNX Models (*.onnx);;All Files (*.*)",
					"Модели ONNX (*.onnx);;Все файлы (*.*)",
					"ONNX-Modelle (*.onnx);;Alle Dateien (*.*)"),
				crl::guard(container.get(), [=](::FileDialog::OpenResult &&result) {
					if (result.paths.isEmpty() || result.paths.front().isEmpty()) {
						return;
					}
					const auto chosen = result.paths.front();
					SparkSettings::setEmbeddingModelPath(chosen);
					reloadEmbeddingAsync(chosen, true);
				}));
		});
	}

	{
		const auto rowBox = makeRowBox(u"reset ai models defaults сброс модели"_q);
		const auto btn = ::Settings::AddButtonWithIcon(
			rowBox,
			Spark::TrValue(
				"Reset AI Models to Packaged Defaults",
				"Сбросить модели ИИ к встроенным по умолчанию",
				"KI-Modelle auf mitgelieferte Standards zurücksetzen"),
			st::settingsButtonLight,
			{ &st::menuIconRestore });
		bindRowButton(btn);
		btn->setClickedCallback([=] {
			const auto defLlm = SparkSettings::defaultLlmModelPath();
			const auto defWhisper = SparkSettings::defaultWhisperModelPath();
			const auto defEmb = SparkSettings::defaultEmbeddingModelPath();
			SparkSettings::setLlmModelPath(defLlm);
			SparkSettings::setWhisperModelPath(defWhisper);
			SparkSettings::setEmbeddingModelPath(defEmb);

			*llmStatus = ModelStatusInfo{
				ModelStatusInfo::State::Loading,
				QFileInfo(defLlm).fileName(),
			};
			*whisperStatus = ModelStatusInfo{
				ModelStatusInfo::State::Loading,
				QFileInfo(defWhisper).fileName(),
			};
			*embeddingStatus = ModelStatusInfo{
				ModelStatusInfo::State::Loading,
				QFileInfo(defEmb).fileName(),
			};

			crl::async([weakContainer, weakController, llmStatus, whisperStatus, embeddingStatus, defLlm, defWhisper, defEmb] {
				LlamaEngine::instance().unload();
				if (QFileInfo::exists(defLlm)) {
					const auto loaded = LlamaEngine::instance().loadModel(defLlm);
					if (!loaded) {
						LlamaEngine::instance().unload();
					}
				}
				WhisperEngine::instance().unload();
				if (QFileInfo::exists(defWhisper)) {
					const auto loaded = WhisperEngine::instance().loadModel(
						defWhisper);
					if (!loaded) {
						WhisperEngine::instance().unload();
					}
				}
				EmbeddingEngine::instance().unload();
				if (QFileInfo::exists(defEmb)) {
					const auto loaded = EmbeddingEngine::instance().loadModel(
						defEmb);
					if (!loaded) {
						EmbeddingEngine::instance().unload();
					}
				}

				auto llmInfo = ComputeModelStatusOnWorker(
					defLlm,
					LlamaEngine::instance().ready(),
					LlamaEngine::instance().loadedModelPath());
				auto whisperInfo = ComputeModelStatusOnWorker(
					defWhisper,
					WhisperEngine::instance().ready(),
					WhisperEngine::instance().loadedModelPath());
				auto embInfo = ComputeModelStatusOnWorker(
					defEmb,
					EmbeddingEngine::instance().ready(),
					EmbeddingEngine::instance().loadedModelPath());

				crl::on_main(weakContainer, [
						weakContainer,
						weakController,
						llmStatus,
						whisperStatus,
						embeddingStatus,
						llmInfo = std::move(llmInfo),
						whisperInfo = std::move(whisperInfo),
						embInfo = std::move(embInfo)] {
					*llmStatus = llmInfo;
					*whisperStatus = whisperInfo;
					*embeddingStatus = embInfo;
					ShowSparkToast(
						weakController.get(),
						weakContainer.get(),
						Spark::Tr(
							"AI models reset to packaged defaults.",
							"Модели ИИ сброшены к встроенным по умолчанию.",
							"KI-Modelle auf mitgelieferte Standards zurückgesetzt."));
				});
			});
		});
	}

	{
		auto langLabel = rpl::single(rpl::empty) | rpl::then(
			rpl::merge(
				mainChanges->events() | rpl::filter([](const QString &key) {
					return key == u"aiTargetLanguage"_q;
				}) | rpl::to_empty,
				UiLangChanged())
		) | rpl::map([] {
			return TargetLanguageDisplayLabel(
				SparkSettings::aiTargetLanguage());
		}) | rpl::distinct_until_changed();

		const auto rowBox = makeRowBox(u"target language перевод язык целевой"_q);
		const auto btn = ::Settings::AddButtonWithLabel(
			rowBox,
			Spark::TrValue(
				"Default Target Language",
				"Целевой язык по умолчанию",
				"Standard-Zielsprache"),
			std::move(langLabel),
			st::settingsButton,
			{ &st::menuIconTranslate });
		bindRowButton(btn);
		btn->setClickedCallback([=] {
			ShowSparkLayerBox(
				weakController.get(),
				weakContainer.get(),
				Box([=](not_null<::Ui::GenericBox*> box) {
					auto languages = std::vector<QString>();
					auto displayLabels = std::vector<QString>();
					for (const auto &option : kTargetLanguageOptions) {
						languages.push_back(QString::fromUtf8(option.stored));
						displayLabels.push_back(
							Spark::Tr(option.en, option.ru, option.de));
					}
					const auto current = SparkSettings::aiTargetLanguage();
					auto selected = 0;
					const auto it = std::find(
						languages.begin(),
						languages.end(),
						current);
					if (it != languages.end()) {
						selected = int(std::distance(languages.begin(), it));
					} else if (!current.isEmpty()) {
						selected = int(languages.size());
						languages.push_back(current);
						displayLabels.push_back(current);
					}
					::SingleChoiceBox(box, {
						.title = Spark::TrValue(
							"Default Target Language",
							"Целевой язык по умолчанию",
							"Standard-Zielsprache"),
						.options = displayLabels,
						.initialSelection = selected,
						.callback = [=](int idx) {
							if (idx >= 0 && idx < int(languages.size())) {
								SparkSettings::setAiTargetLanguage(
									languages[idx]);
							}
						},
					});
				}));
		});
	}

	addBoolToggle(
		Spark::TrValue(
			"Local Voice Transcription (Whisper)",
			"Локальная расшифровка голосовых (Whisper)",
			"Lokale Sprachtranskription (Whisper)"),
		u"voiceTranscriptionEnabled"_q,
		&st::menuIconDiscussion,
		[] { return SparkSettings::voiceTranscriptionEnabled(); },
		[](bool v) { SparkSettings::setVoiceTranscriptionEnabled(v); },
		u"whisper voice transcription расшифровка голосовые"_q);
	addBoolToggle(
		Spark::TrValue(
			"Semantic Message Search",
			"Семантический поиск по сообщениям",
			"Semantische Nachrichtensuche"),
		u"semanticSearchEnabled"_q,
		&st::menuIconSearch,
		[] { return SparkSettings::semanticSearchEnabled(); },
		[](bool v) { SparkSettings::setSemanticSearchEnabled(v); },
		u"semantic search vector семантический поиск"_q);

	{
		const auto rowBox = makeRowBox(u"cpu inference threads потоки вычислений"_q);
		rowBox->add(
			object_ptr<::Ui::FlatLabel>(
				rowBox,
				Spark::TrValue(
					"CPU Inference Threads",
					"Потоки вычислений CPU",
					"CPU-Inferenz-Threads"),
				st::settingsExperimentalTitle),
			st::settingsExperimentalTitlePadding);

		const auto maxThreads = std::clamp(
			std::max({
				16,
				QThread::idealThreadCount() * 2,
				SparkSettings::llmThreads() }),
			16,
			64);

		auto sliderWithLabel = ::Settings::MakeSliderWithLabel(
			rowBox,
			st::settingsScale,
			st::settingsScaleLabel,
			st::normalFont->spacew * 2,
			st::settingsScaleLabel.style.font->width(u"64"_q),
			true);
		rowBox->add(
			std::move(sliderWithLabel.widget),
			st::settingsBigScalePadding);
		const auto slider = sliderWithLabel.slider;
		const auto label = sliderWithLabel.label;

		const auto initialThreads = std::clamp(
			SparkSettings::llmThreads(),
			1,
			maxThreads);
		label->setText(QString::number(initialThreads));

		slider->setPseudoDiscrete(
			maxThreads,
			[](int index) { return 1 + index; },
			initialThreads,
			[=](int count) {
				label->setText(QString::number(count));
			},
			[=](int count) {
				label->setText(QString::number(count));
				SparkSettings::setLlmThreads(count);
			});

		mainChanges->events(
		) | rpl::filter([](const QString &key) {
			return key == u"llmThreads"_q;
		}) | rpl::on_next([=] {
			if (slider->isChanging()) {
				return;
			}
			const auto count = std::clamp(
				SparkSettings::llmThreads(),
				1,
				maxThreads);
			label->setText(QString::number(count));
			slider->setValue((count - 1) / float64(maxThreads - 1));
		}, slider->lifetime());
	}

	{
		auto ctxLabel = rpl::single(rpl::empty) | rpl::then(
			rpl::merge(
				mainChanges->events() | rpl::filter([](const QString &key) {
					return key == u"llmContextSize"_q;
				}) | rpl::to_empty,
				UiLangChanged())
		) | rpl::map([] {
			return Spark::Tr(
				"%1 tokens",
				"%1 токенов",
				"%1 Token").arg(SparkSettings::llmContextSize());
		}) | rpl::distinct_until_changed();

		const auto rowBox = makeRowBox(u"llm context window tokens контекстное окно"_q);
		const auto btn = ::Settings::AddButtonWithLabel(
			rowBox,
			Spark::TrValue(
				"LLM Context Window",
				"Контекстное окно LLM",
				"LLM-Kontextfenster"),
			std::move(ctxLabel),
			st::settingsButton,
			{ &st::menuIconManage });
		bindRowButton(btn);
		btn->setClickedCallback([=] {
			ShowSparkLayerBox(
				weakController.get(),
				weakContainer.get(),
				Box([=](not_null<::Ui::GenericBox*> box) {
					const auto sizes = std::vector<int>{
						512,
						1024,
						2048,
						4096,
						8192,
						16384,
						32768,
					};
					auto labels = std::vector<QString>();
					labels.reserve(sizes.size());
					auto selected = 3;
					const auto current = SparkSettings::llmContextSize();
					for (auto i = 0; i < int(sizes.size()); ++i) {
						labels.push_back(Spark::Tr(
							"%1 tokens",
							"%1 токенов",
							"%1 Token").arg(sizes[i]));
						if (sizes[i] == current) {
							selected = i;
						}
					}
					::SingleChoiceBox(box, {
						.title = Spark::TrValue(
							"LLM Context Window",
							"Контекстное окно LLM",
							"LLM-Kontextfenster"),
						.options = labels,
						.initialSelection = selected,
						.callback = [=](int idx) {
							if (idx >= 0 && idx < int(sizes.size())) {
								const auto chosenSize = sizes[idx];
								if (chosenSize == SparkSettings::llmContextSize()) {
									return;
								}
								SparkSettings::setLlmContextSize(chosenSize);
								crl::async([weakContainer, reloadLlmAsync] {
									if (LlamaEngine::instance().ready()) {
										const auto path = SparkSettings::llmModelPath();
										crl::on_main(weakContainer, [reloadLlmAsync, path] {
											reloadLlmAsync(path, false);
										});
									}
								});
							}
						},
					});
				}));
		});
	}

	addBoolToggle(
		Spark::TrValue(
			"Vulkan GPU Acceleration (LLM & Whisper)",
			"Ускорение GPU Vulkan (LLM и Whisper)",
			"Vulkan-GPU-Beschleunigung (LLM & Whisper)"),
		u"useVulkan"_q,
		&st::menuIconPowerUsage,
		[] { return SparkSettings::useVulkan(); },
		[=](bool v) {
			SparkSettings::setUseVulkan(v);
			crl::async([weakContainer, reloadLlmAsync, reloadWhisperAsync] {
				if (LlamaEngine::instance().ready()) {
					const auto path = SparkSettings::llmModelPath();
					crl::on_main(weakContainer, [reloadLlmAsync, path] {
						reloadLlmAsync(path, false);
					});
				}
				if (WhisperEngine::instance().ready()) {
					const auto wpath = SparkSettings::whisperModelPath();
					crl::on_main(weakContainer, [reloadWhisperAsync, wpath] {
						reloadWhisperAsync(wpath, false);
					});
				}
			});
		},
		u"gpu vulkan whisper llm ускорение"_q);

	addBoolToggle(
		Spark::TrValue(
			"DirectML GPU Acceleration (ONNX Embeddings)",
			"Ускорение GPU DirectML (ONNX-эмбеддинги)",
			"DirectML-GPU-Beschleunigung (ONNX-Embeddings)"),
		u"useDirectML"_q,
		&st::menuIconDevices,
		[] { return SparkSettings::useDirectML(); },
		[=](bool v) {
			SparkSettings::setUseDirectML(v);
			crl::async([weakContainer, reloadEmbeddingAsync] {
				if (EmbeddingEngine::instance().ready()) {
					const auto path = SparkSettings::embeddingModelPath();
					crl::on_main(weakContainer, [reloadEmbeddingAsync, path] {
						reloadEmbeddingAsync(path, false);
					});
				}
			});
		},
		u"gpu directml onnx ускорение"_q);

	{
		const auto rowBox = makeRowBox(
			u"ai model hub benchmark download qwen gemma llama phi deepseek whisper onnx embedding gguf tok/s бенчмарк модели нейросети"_q);
		const auto btn = ::Settings::AddButtonWithIcon(
			rowBox,
			Spark::TrValue(
				"AI Model Hub & Speed Benchmark...",
				"Центр моделей ИИ и бенчмарк скорости...",
				"KI-Modell-Hub & Geschwindigkeits-Benchmark..."),
			st::settingsButton,
			{ &st::menuIconBot });
		bindRowButton(btn);
		btn->setClickedCallback([=] {
			ShowAiModelHubBox(weakController.get(), weakContainer.get());
		});
	}

	if (controller != nullptr) {
		const auto rowBox = makeRowBox(
			u"morning briefing unread digest summary утренняя сводка дайджест"_q);
		const auto btn = ::Settings::AddButtonWithIcon(
			rowBox,
			Spark::TrValue(
				"Morning Briefing (Unread Digest)...",
				"Утренняя сводка (дайджест непрочитанного)...",
				"Morgen-Briefing (Ungelesen-Zusammenfassung)..."),
			st::settingsButton,
			{ &st::menuIconArticle });
		bindRowButton(btn);
		btn->setClickedCallback([=] {
			if (const auto strong = weakController.get()) {
				ShowMorningBriefingBox(strong);
			}
		});
	}

	endSectionDivider(
		"All translation, rewrite, summarization, voice transcription, "
		"and semantic indexing run 100% locally on your device off the "
		"UI thread. ONNX embedding models use a sibling tokenizer.json "
		"when present.",
		"Весь перевод, перефразирование, краткий пересказ, расшифровка "
		"голоса и семантическая индексация выполняются на 100% локально "
		"на вашем устройстве в фоне. Модели эмбеддингов ONNX используют "
		"соседний файл tokenizer.json при наличии.",
		"Alle Übersetzungen, Umformulierungen, Zusammenfassungen, "
		"Sprachtranskriptionen und die semantische Indexierung laufen zu "
		"100 % lokal auf Ihrem Gerät außerhalb des UI-Threads. "
		"ONNX-Embedding-Modelle nutzen bei Bedarf eine benachbarte "
		"tokenizer.json.");
	} // AI

	if (wantPage(SparkSettingsPage::Media)) {
	beginSection(
		"Composer, Voice & Media Studio",
		"Ввод, голос и медиа-студия",
		"Eingabe, Sprache & Medien-Studio");

	if (controller != nullptr) {
		{
			const auto rowBox = makeRowBox(
				u"voice video circle studio round note студия кружки голос"_q);
			const auto btn = ::Settings::AddButtonWithIcon(
				rowBox,
				Spark::TrValue(
					"Voice & Video Circle Studio...",
					"Студия голоса и видеокружков...",
					"Sprach- & Videokreis-Studio..."),
				st::settingsButton,
				{ &st::menuIconVideoChat });
			bindRowButton(btn);
			btn->setClickedCallback([=] {
				if (const auto strong = weakController.get()) {
					MediaStudio::ShowMediaCircleVoiceStudioBox(
						strong,
						strong->activeChatCurrent().peer());
				}
			});
		}

		{
			const auto rowBox = makeRowBox(
				u"record pc system audio wasapi loopback запись системного звука"_q);
			const auto btn = ::Settings::AddButtonWithIcon(
				rowBox,
				Spark::TrValue(
					"Record PC System Audio...",
					"Запись системного звука ПК...",
					"PC-Systemaudio aufnehmen..."),
				st::settingsButton,
				{ &st::menuIconSoundOn });
			bindRowButton(btn);
			btn->setClickedCallback([=] {
				if (const auto strong = weakController.get()) {
					MediaStudio::ShowSystemAudioRecorderBox(
						strong,
						strong->activeChatCurrent().peer());
				}
			});
		}
	}

	addBoolToggle(
		Spark::TrValue(
			"Auto-Trim Silence on Mic Voice Notes",
			"Автообрезка тишины в голосовых с микрофона",
			"Stille in Mikrofon-Sprachnachrichten automatisch kürzen"),
		u"NextGen.AutoTrimVoice"_q,
		&st::menuIconUnmute,
		[] { return NextGen::autoTrimVoiceSilence(); },
		[](bool v) { NextGen::setAutoTrimVoiceSilence(v); },
		u"auto trim silence voice mic тишина обрезка голос"_q);

	{
		const auto rowBox = makeRowBox(
			u"voice pitch semitones morph shift mic питч голос высота тона"_q);
		rowBox->add(
			object_ptr<::Ui::FlatLabel>(
				rowBox,
				Spark::TrValue(
					"Mic Voice Pitch Shift (Semitones)",
					"Изменение тона голоса с микрофона (полутона)",
					"Mikrofon-Tonhöhenverschiebung (Halbtöne)"),
				st::settingsExperimentalTitle),
			st::settingsExperimentalTitlePadding);

		auto sliderWithLabel = ::Settings::MakeSliderWithLabel(
			rowBox,
			st::settingsScale,
			st::settingsScaleLabel,
			st::normalFont->spacew * 2,
			st::settingsScaleLabel.style.font->width(u"+6 st"_q),
			true);
		rowBox->add(
			std::move(sliderWithLabel.widget),
			st::settingsBigScalePadding);
		const auto slider = sliderWithLabel.slider;
		const auto label = sliderWithLabel.label;
		constexpr auto kMinPitch = -6;
		constexpr auto kMaxPitch = 6;
		constexpr auto kPitchCount = (kMaxPitch - kMinPitch) + 1;
		const auto formatPitch = [](int st) -> QString {
			if (st == 0) {
				return Spark::Tr("0 st", "0 пт", "0 HT");
			}
			return Spark::Tr(
				"%1 st",
				"%1 пт",
				"%1 HT").arg(st > 0 ? u"+%1"_q.arg(st) : QString::number(st));
		};
		const auto initPitch = std::clamp(
			NextGen::voicePitchSemitones(),
			kMinPitch,
			kMaxPitch);
		label->setText(formatPitch(initPitch));
		slider->setPseudoDiscrete(
			kPitchCount,
			[](int index) { return kMinPitch + index; },
			initPitch,
			[=](int val) {
				label->setText(formatPitch(val));
			},
			[=](int val) {
				label->setText(formatPitch(val));
				NextGen::setVoicePitchSemitones(val);
			});
		mainChanges->events(
		) | rpl::filter([](const QString &key) {
			return key == u"NextGen.VoicePitch"_q || key == u"NextGen.Changed"_q;
		}) | rpl::on_next([=] {
			if (slider->isChanging()) {
				return;
			}
			const auto val = std::clamp(
				NextGen::voicePitchSemitones(),
				kMinPitch,
				kMaxPitch);
			label->setText(formatPitch(val));
			slider->setValue((val - kMinPitch) / float64(kPitchCount - 1));
		}, slider->lifetime());
	}

	addBoolToggle(
		Spark::TrValue(
			"Punto Layout Flip (Alt+Q)",
			"Переключение раскладки Punto (Alt+Q)",
			"Punto-Tastaturlayout-Wechsel (Alt+Q)"),
		u"NextGen.Punto"_q,
		&st::menuIconTranslate,
		[] { return NextGen::puntoShortcutEnabled(); },
		[](bool v) { NextGen::setPuntoShortcutEnabled(v); },
		u"punto alt+q keyboard layout flip раскладка"_q);

	addBoolToggle(
		Spark::TrValue(
			"Smart Text Snippets (;...)",
			"Умные текстовые сниппеты (;...)",
			"Intelligente Textbausteine (;...)"),
		u"NextGen.Snippets"_q,
		&st::menuIconEdit,
		[] { return NextGen::textSnippetsEnabled(); },
		[](bool v) { NextGen::setTextSnippetsEnabled(v); },
		u"snippets templates ;addr ;sig сниппеты шаблоны"_q);

	if (controller != nullptr) {
		const auto rowBox = makeRowBox(
			u"manage snippets templates управление сниппетами шаблоны"_q);
		const auto btn = ::Settings::AddButtonWithIcon(
			rowBox,
			Spark::TrValue(
				"Manage Snippets...",
				"Управление сниппетами...",
				"Textbausteine verwalten..."),
			st::settingsButton,
			{ &st::menuIconManage });
		bindRowButton(btn);
		btn->setClickedCallback([=] {
			if (const auto strong = weakController.get()) {
				ShowSnippetsManagerBox(strong);
			}
		});
	}

	endSectionDivider(
		"Studio voice & round-video encoding, WASAPI PC loopback audio, "
		"automatic silence trim, voice pitch morph, Punto layout flip, "
		"and smart composer snippets.",
		"Студия голоса и видеокружков, запись системного звука ПК (WASAPI), "
		"автообрезка тишины, изменение тона голоса, переключение раскладки "
		"Punto и умные сниппеты.",
		"Sprach-/Videokreis-Studio, PC-Systemaudio-Aufnahme (WASAPI), "
		"automatische Stille-Kürzung, Tonhöhen-Morphing, Punto-Layoutwechsel "
		"und intelligente Textbausteine.");
	} // Media

	if (wantPage(SparkSettingsPage::Crm)) {
	beginSection(
		"CRM, Snooze & Multi-Account",
		"CRM, Отложенные чаты и Мультиаккаунт",
		"CRM, Schlummern & Multi-Konto");

	if (controller != nullptr) {
		const auto rowBox = makeRowBox(
			u"unified multi account unread inbox общий инбокс непрочитанные аккаунты"_q);
		const auto btn = ::Settings::AddButtonWithIcon(
			rowBox,
			Spark::TrValue(
				"Unified Multi-Account Unread Inbox...",
				"Общий инбокс непрочитанного (все аккаунты)...",
				"Vereinter Multi-Konto-Posteingang..."),
			st::settingsButton,
			{ &st::menuIconChats });
		bindRowButton(btn);
		btn->setClickedCallback([=] {
			if (const auto strong = weakController.get()) {
				ShowUnifiedUnreadInboxBox(strong);
			}
		});
	}

	addBoolToggle(
		Spark::TrValue(
			"Show Sticky Note & CRM Bar in Chat",
			"Показывать панель заметки и CRM-тега в чате",
			"Notiz- & CRM-Leiste im Chat anzeigen"),
		u"NextGen.StickyBar"_q,
		&st::menuIconPin,
		[] { return NextGen::showStickyNoteBarInChat(); },
		[](bool v) { NextGen::setShowStickyNoteBarInChat(v); },
		u"sticky note crm bar tag заметка тег"_q);

	addBoolToggle(
		Spark::TrValue(
			"Hide Snoozed Chats from Main Chat List",
			"Скрывать отложенные чаты из основного списка",
			"Zurückgestellte Chats aus Hauptliste ausblenden"),
		u"NextGen.SnoozeHideInList"_q,
		&st::menuIconSchedule,
		[] { return NextGen::hideSnoozedInChatList(); },
		[](bool v) { NextGen::setHideSnoozedInChatList(v); },
		u"snooze hide collapse triage отложенные скрыть"_q);

	addBoolToggle(
		Spark::TrValue(
			"Account Persona Shield",
			"Индикатор активного аккаунта (Persona Shield)",
			"Konto-Persona-Schutz"),
		u"NextGen.PersonaShield"_q,
		&st::menuIconProfile,
		[] { return NextGen::personaShieldEnabled(); },
		[](bool v) { NextGen::setPersonaShieldEnabled(v); },
		u"account persona shield мультиаккаунт щит"_q);

	addBoolToggle(
		Spark::TrValue(
			"Confirm Public Group Send",
			"Подтверждать отправку в публичные группы",
			"Senden in öffentlichen Gruppen bestätigen"),
		u"NextGen.ConfirmPublicGroup"_q,
		&st::menuIconLock,
		[] { return NextGen::confirmPublicGroupSend(); },
		[](bool v) { NextGen::setConfirmPublicGroupSend(v); },
		u"confirm public group send подтверждение публичная группа"_q);

	if (controller != nullptr) {
		const auto rowBox = makeRowBox(
			u"snoozed chats triage отложенные чаты"_q);
		const auto btn = ::Settings::AddButtonWithIcon(
			rowBox,
			Spark::TrValue(
				"Snoozed Chats...",
				"Отложенные чаты...",
				"Zurückgestellte Chats..."),
			st::settingsButton,
			{ &st::menuIconSchedule });
		bindRowButton(btn);
		btn->setClickedCallback([=] {
			if (const auto strong = weakController.get()) {
				ShowSnoozedChatsBox(strong);
			}
		});
	}

	addBoolToggle(
		Spark::TrValue(
			"Local Named-Pipe CLI IPC (spark_cli.py)",
			"Локальный Named-Pipe IPC для CLI (spark_cli.py)",
			"Lokale Named-Pipe-CLI-IPC (spark_cli.py)"),
		u"NextGen.LocalIpc"_q,
		&st::menuIconExperimental,
		[] { return NextGen::localIpcEnabled(); },
		[](bool v) { NextGen::setLocalIpcEnabled(v); },
		u"named pipe ipc cli spark_cli token канал"_q);

	{
		const auto rowBox = makeRowBox(
			u"copy pipe token path spark_cli.py ipc путь токен"_q);
		const auto btn = ::Settings::AddButtonWithLabel(
			rowBox,
			Spark::TrValue(
				"Copy IPC Pipe & Token Path",
				"Копировать путь Pipe и токена IPC",
				"IPC-Pipe- & Token-Pfad kopieren"),
			rpl::single(u"\\\\.\\pipe\\%1"_q.arg(NextGen::localIpcPipeName())),
			st::settingsButtonLight,
			{ &st::menuIconCopy });
		bindRowButton(btn);
		btn->setClickedCallback([=] {
			const auto pipeFull = u"\\\\.\\pipe\\%1"_q.arg(
				NextGen::localIpcPipeName());
			const auto tokenPath = NextGen::localIpcTokenFilePath();
			const auto summary = u"Pipe: %1\nToken: %2"_q.arg(
				pipeFull,
				tokenPath);
			QGuiApplication::clipboard()->setText(summary);
			ShowSparkToast(
				weakController.get(),
				weakContainer.get(),
				Spark::Tr(
					"Copied IPC pipe and token path:\n%1",
					"Пути Pipe и токена скопированы:\n%1",
					"IPC-Pipe- und Token-Pfad kopiert:\n%1").arg(tokenPath));
		});
	}

	endSectionDivider(
		"Unified multi-account inbox, CRM tags & sticky notes, snoozed "
		"chats triage, persona shield, and authenticated local IPC for "
		"scripts/spark_cli.py.",
		"Общий инбокс всех аккаунтов, CRM-теги и заметки, отложенные чаты, "
		"защита персоны аккаунта и локальный IPC для scripts/spark_cli.py.",
		"Vereinter Multi-Konto-Posteingang, CRM-Tags & Notizen, zurückgestellte "
		"Chats, Persona-Schutz und lokale IPC für scripts/spark_cli.py.");
	} // CRM & Multi-Account

	if (wantPage(SparkSettingsPage::Plugins)) {
	beginSection(
		"Plugins & Marketplace",
		"Плагины и Магазин",
		"Plugins & Store");

	addBoolToggle(
		Spark::TrValue(
			"Enable Python Plugins",
			"Включить Python-плагины",
			"Python-Plugins aktivieren"),
		u"pluginsEnabled"_q,
		&st::menuIconExperimental,
		[] { return SparkSettings::pluginsEnabled(); },
		[](bool enabled) {
			SparkSettings::setPluginsEnabled(enabled);
			if (enabled) {
				Plugins::PythonEngine::instance().requestStart();
			} else {
				crl::async([] {
					Plugins::PythonEngine::instance().stop();
				});
			}
		},
		u"python plugins плагины"_q);

	{
		const auto rowBox = makeRowBox(u"manage plugins installed управление плагинами"_q);
		const auto btn = ::Settings::AddButtonWithIcon(
			rowBox,
			Spark::TrValue(
				"Manage Installed Plugins…",
				"Управление установленными плагинами…",
				"Installierte Plugins verwalten…"),
			st::settingsButton,
			{ &st::menuIconSettings });
		bindRowButton(btn);
		btn->setClickedCallback([=] {
			PluginSettingsBox::Show(container, effectiveAccountId);
		});
	}

	{
		const auto rowBox = makeRowBox(
			u"plugin marketplace store exterapluginssup магазин плагинов"_q);
		const auto btn = ::Settings::AddButtonWithIcon(
			rowBox,
			Spark::TrValue(
				"Open Plugin Marketplace (@exteraPluginsSup)…",
				"Открыть магазин плагинов (@exteraPluginsSup)…",
				"Plugin-Store (@exteraPluginsSup) öffnen…"),
			st::settingsButton,
			{ &st::menuIconDownload });
		bindRowButton(btn);
		btn->setClickedCallback([=] {
			ShowPluginMarketplaceBox(weakController.get(), weakContainer.get());
		});
	}

	if (controller != nullptr) {
		const auto rowBox = makeRowBox(u"dev console hot reload plugin template logs консоль плагинов разработка"_q);
		const auto btn = ::Settings::AddButtonWithIcon(
			rowBox,
			Spark::TrValue(
				"Plugin Dev Console & Hot-Reload...",
				"Консоль разработчика плагинов и Hot-Reload…",
				"Plugin-Entwicklerkonsole & Hot-Reload…"),
			st::settingsButton,
			{ &st::menuIconExperimental });
		bindRowButton(btn);
		btn->setClickedCallback([=] {
			if (const auto strong = weakController.get()) {
				ShowPluginDevConsoleBox(strong);
			}
		});
	}

	if (controller != nullptr) {
		const auto rowBox = makeRowBox(u"command palette ctrl+k палитра команд"_q);
		const auto btn = ::Settings::AddButtonWithIcon(
			rowBox,
			Spark::TrValue(
				"Open Command Palette (Ctrl+K)",
				"Открыть палитру команд (Ctrl+K)",
				"Befehlspalette öffnen (Strg+K)"),
			st::settingsButton,
			{ &st::menuIconSearch });
		bindRowButton(btn);
		btn->setClickedCallback([=] {
			if (weakController) {
				CommandPaletteBox::Show(weakController->widget().get());
			}
		});
	}

	endSectionDivider(
		"Python plugins run with your local process permissions (not a "
		"security sandbox). Review plugin source code before trusting.",
		"Python-плагины выполняются с правами вашего локального процесса "
		"(без изолированной песочницы). Проверяйте исходный код плагина "
		"перед включением.",
		"Python-Plugins laufen mit den Berechtigungen Ihres lokalen "
		"Prozesses (keine Sicherheits-Sandbox). Prüfen Sie den Quellcode "
		"eines Plugins, bevor Sie ihm vertrauen.");
	} // Plugins

	if (wantPage(SparkSettingsPage::Tools) && controller != nullptr) {
		beginSection(
			"Productivity & Backup",
			"Инструменты и резервная копия",
			"Werkzeuge & Backup");

		{
			const auto rowBox = makeRowBox(u"bookmarks закладки star"_q);
			const auto btn = ::Settings::AddButtonWithIcon(
				rowBox,
				Spark::TrValue(
					"Local Bookmarks (★)...",
					"Локальные закладки (★)…",
					"Lokale Lesezeichen (★)…"),
				st::settingsButton,
				{ &st::menuIconFave });
			bindRowButton(btn);
			btn->setClickedCallback([=] {
				if (const auto strong = weakController.get()) {
					ShowLocalBookmarksBox(strong);
				}
			});
		}

		{
			const auto rowBox = makeRowBox(u"math calculator evaluator калькулятор"_q);
			const auto btn = ::Settings::AddButtonWithIcon(
				rowBox,
				Spark::TrValue(
					"Math & Expression Evaluator...",
					"Калькулятор и вычисление выражений…",
					"Mathematik- & Ausdrucksrechner…"),
				st::settingsButton,
				{ &st::menuIconEmojiObjects });
			bindRowButton(btn);
			btn->setClickedCallback([=] {
				if (const auto strong = weakController.get()) {
					ShowMathEvaluatorBox(strong);
				}
			});
		}

		{
			const auto rowBox = makeRowBox(u"backup restore export import json резервная копия бэкап"_q);
			const auto btn = ::Settings::AddButtonWithIcon(
				rowBox,
				Spark::TrValue(
					"Backup & Restore (.sparkbackup.json)...",
					"Резервное копирование (.sparkbackup.json)…",
					"Sichern & Wiederherstellen (.sparkbackup.json)…"),
				st::settingsButton,
				{ &st::menuIconExport });
			bindRowButton(btn);
			btn->setClickedCallback([=] {
				if (const auto strong = weakController.get()) {
					ShowBackupRestoreBox(strong);
				}
			});
		}

		// ---- Spark 3.0 Power Suite ------------------------------------
		beginSection(
			"Spark 3.0 Power Suite",
			"Возможности Spark 3.0",
			"Spark 3.0 Power-Suite");

		const auto addV3Btn = [&](
				const QString &keywords,
				rpl::producer<QString> label,
				const style::icon *icon,
				Fn<void(Window::SessionController*)> onClick) {
			const auto rowBox = makeRowBox(keywords);
			const auto btn = ::Settings::AddButtonWithIcon(
				rowBox,
				std::move(label),
				st::settingsButton,
				{ icon });
			bindRowButton(btn);
			btn->setClickedCallback([weakController, onClick = std::move(onClick)] {
				if (const auto strong = weakController.get()) {
					onClick(strong);
				}
			});
		};

		addV3Btn(
			u"vault anti-delete ttl media archive gallery удаленные хранилище архив"_q,
			Spark::TrValue("Anti-Delete & TTL Media Vault...", "Хранилище удалённых и TTL-медиа…", "Anti-Delete & TTL-Medien-Tresor…"),
			&st::menuIconArchive,
			[](Window::SessionController *c) { ShowAntiDeleteVaultBox(c, nullptr); });

		addV3Btn(
			u"quote cart basket multi-chat цитаты корзина"_q,
			Spark::TrValue("Multi-Chat Quote Cart...", "Корзина цитат (из разных чатов)…", "Multi-Chat Zitat-Warenkorb…"),
			&st::menuIconCopy,
			[](Window::SessionController *c) { ShowQuoteCartBox(c); });

		addV3Btn(
			u"scratchpad notes ctrl+shift+n блокнот заметки"_q,
			Spark::TrValue("Floating Scratchpad (Ctrl+Shift+N)", "Плавающий блокнот (Ctrl+Shift+N)", "Schwebender Notizblock (Ctrl+Shift+N)"),
			&st::menuIconEdit,
			[](Window::SessionController *c) { ToggleFloatingScratchpad(c); });

		addV3Btn(
			u"storage xray cleanup cache disk размер хранилище кэш очистка"_q,
			Spark::TrValue("Storage X-Ray & Selective Cleanup...", "Рентген хранилища и очистка…", "Speicher-Röntgen & Bereinigung…"),
			&st::menuIconClear,
			[](Window::SessionController *c) { ShowStorageXrayBox(c); });

		addV3Btn(
			u"dual language live translate local ai перевод двуязычный"_q,
			Spark::TrValue("Local Live Dual-Language View...", "Локальный двуязычный просмотр…", "Lokale Live-Zweisprachenansicht…"),
			&st::menuIconTranslate,
			[](Window::SessionController *c) { ShowLiveDualLangPanelBox(c, nullptr); });

		addV3Btn(
			u"screen ocr region capture translate ctrl+shift+o экран распознавание"_q,
			Spark::TrValue("Screen Region OCR & Translator (Ctrl+Shift+O)", "OCR области экрана и перевод (Ctrl+Shift+O)", "Bildschirm-OCR & Übersetzer (Ctrl+Shift+O)"),
			&st::menuIconPhoto,
			[](Window::SessionController *c) { StartScreenRegionOcr(c); });

		addV3Btn(
			u"workspaces profile switcher рабочие пространства профили"_q,
			Spark::TrValue("Spark Workspaces (Profile Switcher)...", "Рабочие пространства Spark…", "Spark-Arbeitsbereiche…"),
			&st::menuIconCustomize,
			[](Window::SessionController *c) { ShowWorkspacesBox(c); });

		addV3Btn(
			u"hotkey shortcut remapper keyboard горячие клавиши"_q,
			Spark::TrValue("Visual Hotkey Remapper...", "Настройка горячих клавиш…", "Tastenkürzel anpassen…"),
			&st::menuIconSettings,
			[](Window::SessionController *c) { ShowHotkeyRemapperBox(c); });

		addV3Btn(
			u"chat insights stats analytics chart png аналитика статистика чата"_q,
			Spark::TrValue("Chat Insights Dashboard...", "Аналитика активного чата…", "Chat-Einblicke Dashboard…"),
			&st::menuIconStats,
			[](Window::SessionController *c) { ShowChatInsightsBox(c, nullptr); });

		addV3Btn(
			u"focus mode pomodoro timer custom vip radar sound фокус звук таймер"_q,
			Spark::TrValue("Focus Mode & Custom VIP/Radar Sounds...", "Режим фокуса и звуки VIP / Радара…", "Fokusmodus & Eigene VIP-/Radar-Töne…"),
			&st::menuIconSoundOn,
			[](Window::SessionController *c) { ShowSoundsAndFocusBox(c, nullptr); });

		addV3Btn(
			u"setup wizard onboarding мастер настройки приветствие"_q,
			Spark::TrValue("Run Spark 3.0 Setup Wizard...", "Запустить мастер настройки Spark 3.0…", "Spark 3.0 Einrichtungsassistent…"),
			&st::menuIconInfo,
			[](Window::SessionController *c) { ShowSparkSetupWizardBox(c, true); });

		{
			const auto rowBox = makeRowBox(u"audio mini player мини-плеер"_q);
			const auto btn = ::Settings::AddButtonWithIcon(
				rowBox,
				Spark::TrValue(
					"Floating Always-on-Top Audio Mini-Player",
					"Плавающий мини-плеер поверх всех окон",
					"Schwebender Audio-Miniplayer (immer im Vordergrund)"),
				st::settingsButton,
				{ &st::menuIconSoundOn });
			bindRowButton(btn);
			btn->setClickedCallback([] {
				ToggleAudioMiniPlayer();
			});
		}

		endSectionDivider(
			"Manage private local bookmarks, evaluate expressions offline, "
			"and export or restore Spark preferences and rules as a single "
			".sparkbackup.json file.",
			"Управление приватными локальными закладками, "
			"офлайн-вычисление выражений, а также экспорт и восстановление "
			"настроек и правил Spark в едином файле .sparkbackup.json.",
			"Verwalten Sie private lokale Lesezeichen, berechnen Sie "
			"Ausdrücke offline und exportieren oder sichern Sie "
			"Spark-Einstellungen und -Regeln als einzelne "
			".sparkbackup.json-Datei.");
	}
	::Ui::AddSkip(container);

	if (!searchField) {
		return;
	}
	const auto applySettingsFilter = [=](const QString &rawQuery) {
		const auto trimmed = rawQuery.trimmed();
		if (trimmed.isEmpty()) {
			if (hubWrap) {
				hubWrap->toggle(true, anim::type::instant);
			}
			if (allSectionsWrap) {
				allSectionsWrap->toggle(false, anim::type::instant);
			} else {
				for (const auto &row : searchState->rows) {
					if (row.inner) {
						row.inner->setVisible(true);
					}
					if (row.wrap) {
						row.wrap->toggle(true, anim::type::instant);
					}
				}
				for (const auto &sec : searchState->sections) {
					if (sec.headerInner) {
						sec.headerInner->setVisible(true);
					}
					if (sec.headerWrap) {
						sec.headerWrap->toggle(true, anim::type::instant);
					}
					if (sec.footerInner) {
						sec.footerInner->setVisible(true);
					}
					if (sec.footerWrap) {
						sec.footerWrap->toggle(true, anim::type::instant);
					}
				}
			}
			if (searchState->emptyInner) {
				searchState->emptyInner->setVisible(false);
			}
			if (searchState->emptyWrap) {
				searchState->emptyWrap->toggle(false, anim::type::instant);
			}
			if (container->width() > 0) {
				container->resizeToWidth(container->width());
			}
			return;
		}

		if (hubWrap) {
			hubWrap->toggle(false, anim::type::instant);
		}
		if (allSectionsWrap) {
			allSectionsWrap->toggle(true, anim::type::instant);
		}

		std::unordered_set<int> visibleSections;
		for (const auto &row : searchState->rows) {
			QString haystack = row.keywords;
			if (row.button) {
				haystack += QLatin1Char(' ') + row.button->accessibilityName();
			}
			for (const auto &sec : searchState->sections) {
				if (sec.id == row.sectionId) {
					haystack += QLatin1Char(' ') + sec.sectionKeywords;
					break;
				}
			}
			const bool matched = MatchesSettingsSearch(haystack, trimmed);
			if (row.inner) {
				row.inner->setVisible(matched);
			}
			if (row.wrap) {
				row.wrap->toggle(matched, anim::type::instant);
			}
			if (matched) {
				visibleSections.insert(row.sectionId);
			}
		}
		for (const auto &sec : searchState->sections) {
			const bool showHeader = visibleSections.find(sec.id)
				!= visibleSections.end();
			if (sec.headerInner) {
				sec.headerInner->setVisible(showHeader);
			}
			if (sec.headerWrap) {
				sec.headerWrap->toggle(showHeader, anim::type::instant);
			}
			if (sec.footerInner) {
				sec.footerInner->setVisible(false);
			}
			if (sec.footerWrap) {
				sec.footerWrap->toggle(false, anim::type::instant);
			}
		}
		const bool anyVisible = !visibleSections.empty();
		if (searchState->emptyInner) {
			searchState->emptyInner->setVisible(!anyVisible);
		}
		if (searchState->emptyWrap) {
			searchState->emptyWrap->toggle(!anyVisible, anim::type::instant);
		}
		if (container->width() > 0) {
			container->resizeToWidth(container->width());
		}
	};

	searchField->changes(
	) | rpl::on_next([=] {
		applySettingsFilter(searchField->getLastText());
	}, searchField->lifetime());
}

class SparkSection final : public ::Settings::Section<SparkSection> {
public:
	SparkSection(
		QWidget *parent,
		not_null<Window::SessionController*> controller);

	[[nodiscard]] rpl::producer<QString> title() override;

private:
	void setupContent();

};

SparkSection::SparkSection(
	QWidget *parent,
	not_null<Window::SessionController*> controller)
: Section(parent, controller) {
	setupContent();
}

rpl::producer<QString> SparkSection::title() {
	return Spark::TrValue(
		"Spark Settings",
		"Настройки Spark",
		"Spark-Einstellungen");
}

void SparkSection::setupContent() {
	const auto content = ::Ui::CreateChild<::Ui::VerticalLayout>(this);
	BuildSparkSettingsContent(
		content,
		controller(),
		static_cast<AccountId>(controller()->session().userId().bare),
		SparkSettingsPage::All,
		showOtherMethod());
	::Ui::ResizeFitChild(this, content);
}

#define DEFINE_SPARK_SUBSECTION(ClassName, PageEnum, EnTitle, RuTitle, DeTitle) \
class ClassName final : public ::Settings::Section<ClassName> { \
public: \
	ClassName(QWidget *parent, not_null<Window::SessionController*> controller) \
	: Section(parent, controller) { \
		const auto content = ::Ui::CreateChild<::Ui::VerticalLayout>(this); \
		BuildSparkSettingsContent( \
			content, \
			this->controller(), \
			static_cast<AccountId>(this->controller()->session().userId().bare), \
			PageEnum, \
			nullptr); \
		::Ui::ResizeFitChild(this, content); \
	} \
	[[nodiscard]] rpl::producer<QString> title() override { \
		return Spark::TrValue(EnTitle, RuTitle, DeTitle); \
	} \
};

DEFINE_SPARK_SUBSECTION(
	SparkPrivacySection,
	SparkSettingsPage::Privacy,
	"Privacy, Ghost & Streamer",
	"Приватность, Призрак и Стример",
	"Datenschutz, Geist & Streamer")
DEFINE_SPARK_SUBSECTION(
	SparkAppearanceSection,
	SparkSettingsPage::Appearance,
	"Appearance, Theme & Wallpaper",
	"Внешний вид, Тема и Обои",
	"Darstellung, Design & Hintergrund")
DEFINE_SPARK_SUBSECTION(
	SparkPremiumSection,
	SparkSettingsPage::Premium,
	"Local Telegram Premium",
	"Локальный Telegram Premium",
	"Lokales Telegram Premium")
DEFINE_SPARK_SUBSECTION(
	SparkAiSection,
	SparkSettingsPage::Ai,
	"Local AI, Whisper & Search",
	"Локальный ИИ, Whisper и Поиск",
	"Lokale KI, Whisper & Suche")
DEFINE_SPARK_SUBSECTION(
	SparkMediaSection,
	SparkSettingsPage::Media,
	"Composer, Voice & Media",
	"Ввод, Голос и Медиа",
	"Eingabe, Sprache & Medien")
DEFINE_SPARK_SUBSECTION(
	SparkPluginsSection,
	SparkSettingsPage::Plugins,
	"Plugins & Marketplace",
	"Плагины и Магазин",
	"Plugins & Store")
DEFINE_SPARK_SUBSECTION(
	SparkCrmSection,
	SparkSettingsPage::Crm,
	"CRM, Snooze & Multi-Account",
	"CRM, Snooze и Мультиаккаунт",
	"CRM, Schlummern & Multi-Konto")
DEFINE_SPARK_SUBSECTION(
	SparkToolsSection,
	SparkSettingsPage::Tools,
	"Backup, Bookmarks & Tools",
	"Бэкап, Закладки и Инструменты",
	"Backup, Lesezeichen & Werkzeuge")
#undef DEFINE_SPARK_SUBSECTION

[[nodiscard]] Window::SessionController *ResolveSessionController(
		QWidget *parent,
		AccountId accountId) {
	if (!Core::IsAppLaunched()) {
		return nullptr;
	}
	if (parent) {
		if (const auto window = Core::App().findWindow(parent)) {
			if (const auto sc = window->sessionController()) {
				if (!accountId
					|| static_cast<AccountId>(sc->session().userId().bare)
						== accountId) {
					return sc;
				}
			}
		}
	}
	if (accountId != 0) {
		for (const auto &[index, account] : Core::App().domain().accounts()) {
			if (const auto session = account->maybeSession()) {
				if (static_cast<AccountId>(session->userId().bare)
						== accountId) {
					if (const auto sep = Core::App().separateWindowFor(
							not_null(account.get()))) {
						if (const auto sc = sep->sessionController()) {
							return sc;
						}
					}
					if (const auto prim = Core::App().activePrimaryWindow()) {
						if (const auto sc = prim->sessionController()) {
							if (&sc->session() == session) {
								return sc;
							}
						}
					}
				}
			}
		}
	}
	if (const auto primary = Core::App().activePrimaryWindow()) {
		if (const auto sc = primary->sessionController()) {
			if (!accountId
				|| static_cast<AccountId>(sc->session().userId().bare)
					== accountId) {
				return sc;
			}
		}
	}
	return nullptr;
}

} // namespace

::Settings::Type SparkSettingsId() {
	return SparkSection::Id();
}

::Settings::Type SparkPrivacySettingsId() {
	return SparkPrivacySection::Id();
}

::Settings::Type SparkAppearanceSettingsId() {
	return SparkAppearanceSection::Id();
}

::Settings::Type SparkPremiumSettingsId() {
	return SparkPremiumSection::Id();
}

::Settings::Type SparkAiSettingsId() {
	return SparkAiSection::Id();
}

::Settings::Type SparkMediaSettingsId() {
	return SparkMediaSection::Id();
}

::Settings::Type SparkPluginsSettingsId() {
	return SparkPluginsSection::Id();
}

::Settings::Type SparkCrmSettingsId() {
	return SparkCrmSection::Id();
}

::Settings::Type SparkToolsSettingsId() {
	return SparkToolsSection::Id();
}

void ShowSparkSettingsPreLogin(QWidget *parent) {
	auto box = Box([=](not_null<::Ui::GenericBox*> box) {
		box->setTitle(Spark::TrValue(
			"Spark Settings",
			"Настройки Spark",
			"Spark-Einstellungen"));
		box->setWidth(st::boxWideWidth);
		box->addButton(
			Spark::TrValue("Close", "Закрыть", "Schließen"),
			[=] { box->closeBox(); });
		BuildSparkSettingsContent(box->verticalLayout(), nullptr, 0);
	});
	if (parent && Core::IsAppLaunched()) {
		if (const auto window = Core::App().findWindow(parent)) {
			window->show(std::move(box), ::Ui::LayerOption::CloseOther);
			return;
		}
	}
	::Ui::show(std::move(box));
}

void AddSparkStarIcon(
		not_null<::Ui::SettingsButton*> button,
		bool isDrawerMenu) {
	const auto badge = ::Ui::CreateChild<::Ui::RpWidget>(button.get());
	badge->setAttribute(Qt::WA_TransparentForMouseEvents);

	const auto slotSize = st::menuIconSettings.size();
	const auto badgeSize = slotSize.isEmpty()
		? QSize(style::ConvertScale(24), style::ConvertScale(24))
		: slotSize;
	badge->resize(badgeSize);
	badge->show();

	badge->paintRequest(
	) | rpl::on_next([=] {
		auto p = Painter(badge);
		auto hq = PainterHighQualityEnabler(p);

		const auto w = float64(badge->width());
		const auto h = float64(badge->height());
		const auto side = std::min(w, h);

		const auto mainCenter = QPointF(w * 0.46, h * 0.54);
		const auto mainRadius = side * (isDrawerMenu ? 0.40 : 0.38);
		const auto mainStar = MakeFourPointStarPath(
			mainCenter,
			mainRadius,
			0.08);

		const auto accentCenter = QPointF(w * 0.78, h * 0.24);
		const auto accentRadius = side * 0.16;
		const auto accentStar = MakeFourPointStarPath(
			accentCenter,
			accentRadius,
			0.06);

		auto gradient = QLinearGradient(
			QPointF(w * 0.12, h * 0.12),
			QPointF(w * 0.88, h * 0.88));
		gradient.setColorAt(0.0, QColor(0x38, 0xBD, 0xF8));
		gradient.setColorAt(1.0, QColor(0x25, 0x63, 0xEB));

		p.setPen(Qt::NoPen);
		p.fillPath(mainStar, gradient);
		p.fillPath(accentStar, gradient);
	}, badge->lifetime());

	button->sizeValue(
	) | rpl::on_next([=](const QSize &s) {
		badge->moveToLeft(
			button->st().iconLeft
				+ (badgeSize.width() - badge->width()) / 2,
			(s.height() - badge->height()) / 2,
			s.width());
	}, badge->lifetime());
}

SparkSettingsBox::SparkSettingsBox(QWidget *, AccountId accountId)
: _accountId(accountId) {
}

SparkSettingsBox::~SparkSettingsBox() {
	SparkSettings::sync();
}

void SparkSettingsBox::prepare() {
	setTitle(Spark::TrValue(
		"Spark Settings",
		"Настройки Spark",
		"Spark-Einstellungen"));
	setDimensions(st::boxWideWidth, st::boxMaxListHeight);
	addButton(
		Spark::TrValue("Close", "Закрыть", "Schließen"),
		[=] { closeBox(); });

	auto content = object_ptr<::Ui::VerticalLayout>(this);
	BuildSparkSettingsContent(
		content.data(),
		ResolveSessionController(this, _accountId),
		_accountId);
	setInnerWidget(std::move(content));
}

void SparkSettingsBox::Show(QWidget *parent, AccountId accountId) {
	if (const auto sc = ResolveSessionController(parent, accountId)) {
		sc->showSettings(SparkSettingsId());
		return;
	}
	if (!accountId) {
		ShowSparkSettingsPreLogin(parent);
		return;
	}
	ShowSparkLayerBox(nullptr, parent, Box<SparkSettingsBox>(accountId));
}

#else // SPARK_DESKTOP_BUILD

namespace {

QLabel *Label(QWidget *parent, const QString &text) {
	const auto label = new QLabel(text, parent);
	label->setTextFormat(Qt::PlainText);
	label->setWordWrap(true);
	return label;
}

QVBoxLayout *Page(QTabWidget *tabs, const QString &title) {
	const auto page = new QWidget(tabs);
	const auto layout = new QVBoxLayout(page);
	const auto scroll = new QScrollArea(tabs);
	scroll->setWidgetResizable(true);
	scroll->setFrameShape(QFrame::NoFrame);
	scroll->setWidget(page);
	tabs->addTab(scroll, title);
	return layout;
}

} // namespace

SparkSettingsBox::SparkSettingsBox(QWidget *parent, AccountId accountId)
: QDialog(parent)
, _accountId(accountId) {
	setAttribute(Qt::WA_DeleteOnClose);
	setProperty("sparkSensitiveOverlay", true);
	setObjectName(QStringLiteral("sparkSettings"));
	setWindowTitle(Spark::Tr(
		"Spark Settings",
		"Настройки Spark",
		"Spark-Einstellungen"));
	const auto layout = new QVBoxLayout(this);
	layout->addWidget(Label(
		this,
		Spark::Tr(
			"Spark • local controls\nThese preferences apply to this installation. Existing per-chat ghost overrides take precedence.",
			"Spark • локальные настройки\nЭти параметры применяются к данной установке. Настройки режима призрака для отдельных чатов имеют приоритет.",
			"Spark • Lokale Einstellungen\nDiese Einstellungen gelten für diese Installation. Chat-spezifische Geistermodus-Regeln haben Vorrang.")));
	const auto tabs = new QTabWidget(this);
	layout->addWidget(tabs);

	const auto privacy = Page(
		tabs,
		Spark::Tr("Privacy", "Приватность", "Datenschutz"));
	const auto ghost = [this, privacy](
			GhostSubMode mode,
			const QString &name,
			const QString &label,
			const QString &description) {
		addToggle(
			privacy,
			name,
			label,
			[mode] { return SparkSettings::ghostEnabled(mode); },
			[this, mode](bool enabled) {
				auto mask = SparkSettings::ghostSubModes();
				ghostSet(mask, mode, enabled);
				SparkSettings::setGhostSubModes(mask);
				if (enabled
					&& mode == GhostSubMode::OnlineStatus
					&& hasHost(_accountId)) {
					host(_accountId).sendAccountUpdateStatus(true);
				}
			},
			description);
	};
	ghost(
		GhostSubMode::OnlineStatus,
		QStringLiteral("sparkGhostOffline"),
		Spark::Tr(
			"Always appear offline",
			"Всегда быть не в сети",
			"Immer offline erscheinen"),
		Spark::Tr(
			"Suppress online reports. Sending or other devices can still affect server-visible activity.",
			"Подавляет отправку статуса «в сети». Отправка сообщений или другие устройства могут влиять на видимость на сервере.",
			"Unterdrückt Online-Meldungen. Das Senden oder andere Geräte können serverseitige Aktivität weiterhin beeinflussen."));
	ghost(
		GhostSubMode::ReadReceipts,
		QStringLiteral("sparkGhostReads"),
		Spark::Tr(
			"Do not send read receipts",
			"Не отправлять отчёты о прочтении",
			"Keine Lesebestätigungen senden"),
		Spark::Tr(
			"Keep local read watermarks; do not send automatic read-history requests. Explicit manual reads are intentional.",
			"Сохраняет локальные отметки прочтения; не отправляет автоматические запросы на прочтение. Ручная отметка выполняется намеренно.",
			"Behält lokale Lesemarkierungen; sendet keine automatischen Lesebestätigungen. Explizites manuelles Lesen bleibt möglich."));
	ghost(
		GhostSubMode::Stories,
		QStringLiteral("sparkGhostStories"),
		Spark::Tr(
			"Do not report story views",
			"Не отправлять просмотры историй",
			"Story-Aufrufe nicht melden"),
		Spark::Tr(
			"Suppress both story read notifications and view increments.",
			"Подавляет как уведомления о просмотре историй, так и счётчик просмотров.",
			"Unterdrückt sowohl Lesebenachrichtigungen als auch Aufrufzähler für Stories."));
	ghost(
		GhostSubMode::TypingActions,
		QStringLiteral("sparkGhostTyping"),
		Spark::Tr(
			"Hide typing / recording / upload activity",
			"Скрыть статус набора / записи / загрузки",
			"Tipp-, Aufnahme- & Upload-Aktivität verbergen"),
		Spark::Tr(
			"Gate outbound activity reports, not local recording or transfer progress.",
			"Блокирует исходящие отчёты активности, не влияя на локальную запись или загрузку.",
			"Blockiert ausgehende Aktivitätsmeldungen, nicht den lokalen Aufnahme- oder Übertragungsfortschritt."));
	addToggle(
		privacy,
		QStringLiteral("sparkReadOnSend"),
		Spark::Tr(
			"Send real reads when replying",
			"Отправлять прочтение при ответе",
			"Lesebestätigung beim Antworten senden"),
		[] { return SparkSettings::sendReadOnOutgoing(); },
		[](bool value) { SparkSettings::setSendReadOnOutgoing(value); },
		Spark::Tr(
			"Opt-in exception to ghost reads. Leave off if you want chats to remain unread on the server.",
			"Исключение для режима призрака. Оставьте выключенным, чтобы чаты оставались непрочитанными на сервере.",
			"Optionale Ausnahme vom Geistermodus. Deaktiviert lassen, damit Chats auf dem Server ungelesen bleiben."));
	const auto panic = new QPushButton(
		Spark::Tr(
			"Enable streamer cover • Ctrl+Shift+H to exit",
			"Включить экран стримера • Ctrl+Shift+H для выхода",
			"Streamer-Abdeckung aktivieren • Strg+Umschalt+H zum Beenden"),
		this);
	panic->setObjectName(QStringLiteral("sparkEnableStreamer"));
	panic->setEnabled(_accountId != 0 && hasHost(_accountId));
	privacy->addWidget(panic);
	connect(panic, &QPushButton::clicked, this, [accountId = _accountId] {
		SparkSettings::setStreamerMode(true);
		AntiDeleteController::instance().purgeAll();
		if (hasHost(accountId)) {
			host(accountId).clearDeletedBadges();
		}
		privacyModeChanged(true);
	});
	privacy->addWidget(Label(
		this,
		Spark::Tr(
			"Streamer mode covers registered app windows and closes local AI/settings overlays. It is visual protection, not a guarantee against other devices or external capture tools.",
			"Режим стримера закрывает окна приложения и скрывает локальный ИИ и настройки. Это визуальная защита, а не гарантия от других устройств или внешних средств захвата.",
			"Der Streamer-Modus verdeckt registrierte Anwendungsfenster und schließt lokale KI-/Einstellungs-Overlays. Dies ist ein visueller Schutz, keine Garantie gegen andere Geräte oder externe Aufnahmewerkzeuge.")));
	privacy->addStretch();

	const auto ai = Page(
		tabs,
		Spark::Tr("Local AI", "Локальный ИИ", "Lokale KI"));
	addToggle(
		ai,
		QStringLiteral("sparkSemanticSearch"),
		Spark::Tr(
			"Semantic search",
			"Семантический поиск",
			"Semantische Suche"),
		[] { return SparkSettings::semanticSearchEnabled(); },
		[](bool value) { SparkSettings::setSemanticSearchEnabled(value); });
	addToggle(
		ai,
		QStringLiteral("sparkWhisper"),
		Spark::Tr(
			"Local voice transcription",
			"Локальная расшифровка голоса",
			"Lokale Sprachtranskription"),
		[] { return SparkSettings::voiceTranscriptionEnabled(); },
		[](bool value) { SparkSettings::setVoiceTranscriptionEnabled(value); });
	ai->addWidget(Label(
		this,
		Spark::Tr(
			"Qwen: Ctrl+Shift+T translates a draft to English; Ctrl+Shift+R rewrites it. Whisper: use the menu on a downloaded voice message. Search and unread digest: Ctrl+K. Model work runs locally, off the UI thread.",
			"Qwen: Ctrl+Shift+T переводит черновик, Ctrl+Shift+R перефразирует его. Whisper: используйте меню загруженного голосового сообщения. Поиск и сводка: Ctrl+K. Модели работают локально в фоне.",
			"Qwen: Strg+Umschalt+T übersetzt einen Entwurf; Strg+Umschalt+R formuliert ihn um. Whisper: nutzen Sie das Menü einer heruntergeladenen Sprachnachricht. Suche & Zusammenfassung: Strg+K. Modelle laufen lokal im Hintergrund.")));
	const auto addModel = [this, ai](
			const QString &label,
			std::function<QString()> read,
			std::function<void(QString)> write,
			const QString &filter) {
		const auto button = new QPushButton(label, this);
		const auto status = Label(
			this,
			QFileInfo(read()).isFile()
				? Spark::Tr(
					"Model file available",
					"Файл модели найден",
					"Modelldatei vorhanden")
				: Spark::Tr(
					"Model file missing",
					"Файл модели не найден",
					"Modelldatei fehlt"));
		ai->addWidget(button);
		ai->addWidget(status);
		connect(button, &QPushButton::clicked, this, [this, read, write, filter, status] {
			const auto path = QFileDialog::getOpenFileName(
				this,
				Spark::Tr(
					"Choose local model",
					"Выберите локальную модель",
					"Lokales Modell wählen"),
				read(),
				filter);
			if (path.isEmpty()) {
				return;
			}
			write(path);
			status->setText(Spark::Tr(
				"Selected: %1",
				"Выбрано: %1",
				"Ausgewählt: %1").arg(
				QFileInfo(path).fileName()));
		});
	};
	addModel(
		Spark::Tr("Choose Qwen GGUF", "Выбрать Qwen GGUF", "Qwen-GGUF wählen"),
		[] { return SparkSettings::llmModelPath(); },
		[](QString value) { SparkSettings::setLlmModelPath(value); },
		Spark::Tr(
			"GGUF models (*.gguf)",
			"Модели GGUF (*.gguf)",
			"GGUF-Modelle (*.gguf)"));
	addModel(
		Spark::Tr(
			"Choose Whisper model",
			"Выбрать модель Whisper",
			"Whisper-Modell wählen"),
		[] { return SparkSettings::whisperModelPath(); },
		[](QString value) { SparkSettings::setWhisperModelPath(value); },
		Spark::Tr(
			"Whisper models (*.bin)",
			"Модели Whisper (*.bin)",
			"Whisper-Modelle (*.bin)"));
	addModel(
		Spark::Tr(
			"Choose E5 ONNX model",
			"Выбрать модель E5 ONNX",
			"E5-ONNX-Modell wählen"),
		[] { return SparkSettings::embeddingModelPath(); },
		[](QString value) { SparkSettings::setEmbeddingModelPath(value); },
		Spark::Tr(
			"ONNX models (*.onnx)",
			"Модели ONNX (*.onnx)",
			"ONNX-Modelle (*.onnx)"));
	ai->addWidget(Label(
		this,
		Spark::Tr(
			"The embedding model requires its matching tokenizer.json beside it. File availability does not prove model compatibility.",
			"Модели эмбеддингов требуется соответствующий файл tokenizer.json рядом с ней. Наличие файла не гарантирует совместимость модели.",
			"Das Embedding-Modell benötigt die passende tokenizer.json daneben. Die Verfügbarkeit der Datei beweist keine Modellkompatibilität.")));
	const auto threads = new QSpinBox(this);
	threads->setObjectName(QStringLiteral("sparkLlmThreads"));
	threads->setRange(1, 64);
	threads->setValue(SparkSettings::llmThreads());
	threads->setPrefix(Spark::Tr(
		"Inference threads: ",
		"Потоки вычислений: ",
		"Inferenz-Threads: "));
	ai->addWidget(threads);
	connect(threads, &QSpinBox::valueChanged, this, [](int value) {
		SparkSettings::setLlmThreads(value);
	});
	ai->addStretch();

	const auto history = Page(
		tabs,
		Spark::Tr("History", "История", "Verlauf"));
	addToggle(
		history,
		QStringLiteral("sparkSaveOwnDeletes"),
		Spark::Tr(
			"Keep messages I delete locally",
			"Сохранять удалённые мной сообщения локально",
			"Selbst gelöschte Nachrichten lokal behalten"),
		[] { return SparkSettings::saveSelfDeleted(); },
		[](bool value) { SparkSettings::setSaveSelfDeleted(value); });
	addToggle(
		history,
		QStringLiteral("sparkSaveTtl"),
		Spark::Tr(
			"Retain expired messages that were already cached",
			"Сохранять истёкшие уже кэшированные сообщения",
			"Abgelaufene bereits zwischengespeicherte Nachrichten behalten"),
		[] { return SparkSettings::saveTtlExpiredMessages(); },
		[](bool value) { SparkSettings::setSaveTtlExpiredMessages(value); },
		Spark::Tr(
			"Local retention only. It cannot recover media or messages this installation never received.",
			"Только локальное хранение. Не может восстановить медиа или сообщения, которые этот клиент не получал.",
			"Nur lokale Aufbewahrung. Medien oder Nachrichten, die diese Installation nie empfangen hat, können nicht wiederhergestellt werden."));
	history->addWidget(Label(
		this,
		Spark::Tr(
			"Anti-recall and edit history capture received content before deletion/editing. Use View Edit & Delete History in a message menu. The archive uses SQLCipher and a protected random local key; account data is not exported here.",
			"Анти-удаление и история правок сохраняют полученный контент до удаления или изменения. Используйте «История правок и удалений» в меню сообщения. Архив использует SQLCipher и защищённый локальный ключ; данные аккаунта не экспортируются.",
			"Löschschutz und Bearbeitungsverlauf sichern empfangene Inhalte vor dem Löschen/Bearbeiten. Nutzen Sie „Bearbeitungs- & Löschverlauf“ im Nachrichtenmenü. Das Archiv verwendet SQLCipher und einen geschützten lokalen Schlüssel; Kontodaten werden hier nicht exportiert.")));
	const auto opacity = new QSpinBox(this);
	opacity->setRange(10, 100);
	opacity->setValue(qRound(SparkSettings::deletedBubbleOpacity() * 100));
	opacity->setPrefix(Spark::Tr(
		"Deleted bubble opacity: ",
		"Прозрачность удалённых: ",
		"Deckkraft gelöschter Blasen: "));
	opacity->setSuffix(QStringLiteral("%"));
	history->addWidget(opacity);
	connect(opacity, &QSpinBox::valueChanged, this, [](int value) {
		SparkSettings::setDeletedBubbleOpacity(value / 100.);
	});
	history->addStretch();

	const auto plugins = Page(
		tabs,
		Spark::Tr("Plugins", "Плагины", "Plugins"));
	plugins->addWidget(Label(
		this,
		Spark::Tr(
			"Desktop Python compatibility layer: native message/app events, menus and descriptor settings. Plugins currently run with process permissions, NOT a security sandbox. Android JVM/Xposed hooks and server entitlements are not provided.",
			"Слой совместимости Python для ПК: нативные события сообщений/приложения, меню и настройки дескрипторов. Плагины работают с правами процесса, БЕЗ изолированной песочницы. Хуки Android JVM/Xposed и серверные привилегии не предоставляются.",
			"Desktop-Python-Kompatibilitätsschicht: native Nachrichten-/App-Ereignisse, Menüs und Deskriptor-Einstellungen. Plugins laufen derzeit mit Prozessrechten, NICHT in einer Sicherheits-Sandbox. Android-JVM/Xposed-Hooks und serverseitige Berechtigungen sind nicht enthalten.")));
	const auto manager = new QPushButton(
		Spark::Tr(
			"Open trusted plugin manager",
			"Открыть менеджер плагинов",
			"Vertrauenswürdigen Plugin-Manager öffnen"),
		this);
	manager->setObjectName(QStringLiteral("sparkPluginManager"));
	plugins->addWidget(manager);
	connect(manager, &QPushButton::clicked, this, [this] {
		ShowPluginManager(this, _accountId);
	});
	plugins->addStretch();

	const auto buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
	if (const auto closeBtn = buttons->button(QDialogButtonBox::Close)) {
		closeBtn->setText(Spark::Tr("Close", "Закрыть", "Schließen"));
	}
	layout->addWidget(buttons);
	connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::close);
	SparkSettings::changes() | rpl::on_next([this](const QString &) {
		refresh();
	}, _changes);
}

SparkSettingsBox::~SparkSettingsBox() {
	_changes.destroy();
	SparkSettings::sync();
}

void SparkSettingsBox::Show(QWidget *parent, AccountId accountId) {
	if (!parent || SparkSettings::streamerMode()) {
		return;
	}
	for (const auto widget : QApplication::topLevelWidgets()) {
		if (widget && widget->objectName() == QStringLiteral("sparkSettings")) {
			widget->show();
			widget->raise();
			widget->activateWindow();
			return;
		}
	}
	if (!accountId) {
		accountId = host().activeAccountId();
	}
	const auto box = new SparkSettingsBox(parent, accountId);
	box->show();
	box->raise();
	box->activateWindow();
}

void SparkSettingsBox::addToggle(
		QVBoxLayout *layout,
		const QString &name,
		const QString &label,
		std::function<bool()> read,
		std::function<void(bool)> write,
		const QString &description) {
	const auto field = new QCheckBox(label, this);
	field->setObjectName(name);
	field->setChecked(read());
	layout->addWidget(field);
	if (!description.isEmpty()) {
		layout->addWidget(Label(this, description));
	}
	_toggles.emplace_back(field, std::move(read));
	connect(field, &QCheckBox::toggled, this, [write = std::move(write)](bool value) {
		write(value);
	});
}

void SparkSettingsBox::refresh() {
	for (const auto &[field, read] : _toggles) {
		const auto blocked = QSignalBlocker(field);
		field->setChecked(read());
	}
}

#endif // SPARK_DESKTOP_BUILD

} // namespace Spark::Ui
