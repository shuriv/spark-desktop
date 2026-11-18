#include "spark/ui/command_palette_box.h"

#include "spark/features/anti_delete_controller.h"
#include "spark/features/spark_media_radar.h"
#include "spark/features/spark_power_tools.h"
#include "spark/media/spark_media_studio.h"
#include "spark/plugins/spark_plugin_engine.h"
#include "spark/spark_host.h"
#include "spark/spark_i18n.h"
#include "spark/spark_runtime.h"
#include "spark/spark_settings.h"
#include "spark/ui/plugin_settings_box.h"
#include "spark/ui/revisions_box.h"
#include "spark/ui/spark_batch3_ui.h"
#include "spark/ui/spark_nextgen_ui.h"
#include "spark/ui/spark_power_boxes.h"
#include "spark/ui/spark_settings_box.h"
#include "spark/ui/spark_theme_studio.h"

#include <QtCore/QEvent>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QTimer>
#include <QtGui/QClipboard>
#include <QtGui/QGuiApplication>
#include <QtGui/QKeyEvent>

#include <algorithm>
#include <functional>
#include <map>
#include <utility>
#include <vector>

#if defined(SPARK_DESKTOP_BUILD)
#include "api/api_common.h"
#include "api/api_sending.h"
#include "apiwrap.h"
#include "base/unixtime.h"
#include "base/weak_ptr.h"
#include "boxes/abstract_box.h"
#include "core/application.h"
#include "data/data_chat_participant_status.h"
#include "data/data_document.h"
#include "data/data_document_media.h"
#include "data/data_drafts.h"
#include "data/data_forum_topic.h"
#include "data/data_groups.h"
#include "data/data_media_types.h"
#include "data/data_peer.h"
#include "data/data_photo.h"
#include "data/data_saved_sublist.h"
#include "data/data_session.h"
#include "data/data_user.h"
#include "dialogs/dialogs_indexed_list.h"
#include "dialogs/dialogs_key.h"
#include "dialogs/dialogs_main_list.h"
#include "dialogs/dialogs_row.h"
#include "history/history.h"
#include "history/history_item.h"
#include "history/history_item_components.h"
#include "history/history_item_text.h"
#include "history/view/history_view_element.h"
#include "main/main_session.h"
#include <QtWidgets/QTextEdit>
#include "settings/settings_common.h"
#include "ui/layers/generic_box.h"
#include "ui/text/format_values.h"
#include "ui/text/text_entity.h"
#include "ui/toast/toast.h"
#include "ui/ui_utility.h"
#include "ui/vertical_list.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/widgets/labels.h"
#include "ui/widgets/popup_menu.h"
#include "ui/wrap/slide_wrap.h"
#include "ui/wrap/vertical_layout.h"
#include "window/window_controller.h"
#include "window/window_session_controller.h"
#include <rpl/variable.h>
#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "styles/style_settings.h"
#include "styles/style_widgets.h"
#else
#include <QtWidgets/QApplication>
#include <QtWidgets/QDialog>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QListWidget>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QTextBrowser>
#include <QtWidgets/QVBoxLayout>
#endif

namespace Spark::Ui {
namespace {

constexpr auto kSearchLimit = 20;
constexpr auto kDigestLimit = 40;
constexpr auto kDebounceMs = 180;

[[nodiscard]] QString EffectiveTargetLanguage() {
	const auto configured = SparkSettings::aiTargetLanguage().trimmed();
	return configured.isEmpty() ? QStringLiteral("English") : configured;
}

[[nodiscard]] QString DisplayAiLanguageName(const QString &raw) {
	const auto lower = raw.trimmed().toLower();
	if (lower == u"russian"_q) {
		return Spark::Tr("Russian", "Русский", "Russisch");
	} else if (lower == u"english"_q) {
		return Spark::Tr("English", "Английский", "Englisch");
	} else if (lower == u"german"_q) {
		return Spark::Tr("German", "Немецкий", "Deutsch");
	} else if (lower == u"spanish"_q) {
		return Spark::Tr("Spanish", "Испанский", "Spanisch");
	} else if (lower == u"french"_q) {
		return Spark::Tr("French", "Французский", "Französisch");
	} else if (lower == u"chinese"_q) {
		return Spark::Tr("Chinese", "Китайский", "Chinesisch");
	} else if (lower == u"ukrainian"_q) {
		return Spark::Tr("Ukrainian", "Украинский", "Ukrainisch");
	}
	return raw;
}

struct GhostEntry {
	GhostSubMode mode;
	const char *en;
	const char *ru;
	const char *de;
};

constexpr GhostEntry kGhosts[] = {
	{ GhostSubMode::ReadReceipts, "Read receipts", "Статус прочтения", "Lesebestätigungen" },
	{ GhostSubMode::Stories, "Stories", "Истории", "Stories" },
	{ GhostSubMode::OnlineStatus, "Online status", "Статус онлайн", "Online-Status" },
	{ GhostSubMode::TypingActions, "Typing actions", "Статус набора", "Tipp-Status" },
};

[[nodiscard]] QString GhostLabel(const GhostEntry &entry) {
	return QStringLiteral("%1: %2").arg(
		Spark::Tr(entry.en, entry.ru, entry.de),
		SparkSettings::ghostEnabled(entry.mode)
			? Spark::Tr("ON", "ВКЛ", "EIN")
			: Spark::Tr("OFF", "ВЫКЛ", "AUS"));
}

#if defined(SPARK_DESKTOP_BUILD)

constexpr const char *kAiLanguages[] = {
	"Russian",
	"English",
	"German",
	"Spanish",
	"French",
	"Chinese",
	"Ukrainian",
};

[[nodiscard]] Window::Controller *ResolveWindowController(QWidget *widget) {
	if (widget) {
		if (const auto found = Core::App().findWindow(widget)) {
			return found;
		}
	}
	return Core::App().activeWindow();
}

[[nodiscard]] Window::SessionController *ResolveSessionController(
		QWidget *widget) {
	const auto window = ResolveWindowController(widget);
	return window ? window->sessionController() : nullptr;
}

[[nodiscard]] Window::SessionController *ResolveWindowSessionController(
		QWidget *parent,
		AccountId accountId) {
	if (!Core::IsAppLaunched()) {
		return nullptr;
	}
	if (parent) {
		if (const auto window = Core::App().findWindow(parent)) {
			if (const auto sc = window->sessionController()) {
				return sc;
			}
		}
	}
	if (accountId != 0 && hasHost(accountId)) {
		if (const auto mainWin = host(accountId).mainWindow()) {
			if (const auto window = Core::App().findWindow(mainWin)) {
				if (const auto sc = window->sessionController()) {
					return sc;
				}
			}
		}
	}
	if (const auto active = Core::App().activeWindow()) {
		return active->sessionController();
	}
	return nullptr;
}

[[nodiscard]] bool HasMathOperator(const QString &query) {
	for (const auto ch : query) {
		if (ch == QLatin1Char('+')
			|| ch == QLatin1Char('-')
			|| ch == QLatin1Char('*')
			|| ch == QLatin1Char('/')
			|| ch == QLatin1Char('^')
			|| ch == QLatin1Char('(')
			|| ch == QLatin1Char(')')) {
			return true;
		}
	}
	return false;
}

[[nodiscard]] MathEvalResult EvaluatePaletteMath(const QString &rawQuery) {
	const auto trimmed = rawQuery.trimmed();
	if (trimmed.isEmpty()) {
		return {};
	}
	if (trimmed.startsWith(QLatin1Char('='))) {
		const auto expr = trimmed.mid(1).trimmed();
		return expr.isEmpty()
			? MathEvalResult{}
			: PowerTools::evaluateMathExpression(expr);
	}
	if (HasMathOperator(trimmed)) {
		return PowerTools::evaluateMathExpression(trimmed);
	}
	return {};
}

enum class PaletteQuickActionKind {
	ThemeStudio,
	PluginMarketplace,
	UnifiedUnreadInbox,
	MorningBriefing,
	AiModelHub,
	VoiceCircleStudio,
	SystemAudioRecorder,
	SnoozedChats,
	SnippetsManager,
	DeveloperInspectorClipboard,
	Bookmarks,
	SpamAndShadowban,
	MathEvaluator,
	DeviceModel,
	BackupRestore,
	RadarFeed,
	AudioMiniPlayer,
	AppearanceMaterial,
	TileTwoPanes,
	TileThreePanes,
};

struct PaletteQuickAction {
	PaletteQuickActionKind kind;
	const char *en;
	const char *ru;
	const char *de;
	std::initializer_list<const char*> keywords;
};

constexpr PaletteQuickAction kPaletteQuickActions[] = {
	{
		PaletteQuickActionKind::ThemeStudio,
		"Theme & Wallpaper Studio",
		"Студия тем и обоев",
		"Design- & Hintergrund-Studio",
		{
			"theme", "themes", "color", "colors", "palette", "wallpaper",
			"background", "studio", "тема", "темы", "цвет", "цвета", "обои",
			"фон", "студия", "design", "farbe", "farben", "hintergrund",
		},
	},
	{
		PaletteQuickActionKind::PluginMarketplace,
		"Plugin Marketplace (@exteraPluginsSup)",
		"Магазин плагинов (@exteraPluginsSup)",
		"Plugin-Marktplatz (@exteraPluginsSup)",
		{
			"plugin", "plugins", "store", "marketplace", "extera",
			"плагин", "плагины", "магазин", "маркет", "marktplatz",
		},
	},
	{
		PaletteQuickActionKind::UnifiedUnreadInbox,
		"Unified Multi-Account Unread Inbox",
		"Общий инбокс непрочитанного",
		"Vereinter Multi-Konto-Posteingang",
		{
			"unread", "inbox", "multi", "account", "accounts", "unified",
			"инбокс", "непрочит", "аккаунт", "общий",
			"posteingang", "ungelesen", "konto",
		},
	},
	{
		PaletteQuickActionKind::MorningBriefing,
		"Morning Briefing (Unread Digest)",
		"Утренняя сводка (дайджест непрочитанного)",
		"Morgen-Briefing (Ungelesen-Zusammenfassung)",
		{
			"morning", "briefing", "digest", "unread", "summary",
			"утро", "утренняя", "сводка", "дайджест", "пересказ",
			"morgen", "zusammenfassung",
		},
	},
	{
		PaletteQuickActionKind::AiModelHub,
		"AI Model Hub & Speed Benchmark",
		"Центр моделей ИИ и бенчмарк скорости",
		"KI-Modell-Hub & Geschwindigkeits-Benchmark",
		{
			"ai", "model", "hub", "benchmark", "qwen", "whisper", "gguf", "tok",
			"ии", "модел", "бенчмарк", "скорость", "центр",
			"modell", "geschwindigkeit",
		},
	},
	{
		PaletteQuickActionKind::VoiceCircleStudio,
		"Voice & Video Circle Studio",
		"Студия голоса и видеокружков",
		"Sprach- & Videokreis-Studio",
		{
			"voice", "circle", "video", "round", "studio", "transcode",
			"голос", "кружок", "кружки", "видео", "студия",
			"sprache", "videokreis", "studio",
		},
	},
	{
		PaletteQuickActionKind::SystemAudioRecorder,
		"Record PC System Audio",
		"Запись системного звука ПК",
		"PC-Systemaudio aufnehmen",
		{
			"record", "system", "audio", "wasapi", "loopback", "pc", "desktop",
			"запись", "системн", "звук", "пк", "аудио",
			"aufnahme", "systemaudio",
		},
	},
	{
		PaletteQuickActionKind::SnoozedChats,
		"Snoozed Chats",
		"Отложенные чаты",
		"Zurückgestellte Chats",
		{
			"snooze", "snoozed", "triage", "later", "wake",
			"отлож", "напомн", "чаты",
			"zurückgestellt", "schlummern",
		},
	},
	{
		PaletteQuickActionKind::SnippetsManager,
		"Manage Smart Text Snippets",
		"Управление текстовыми сниппетами",
		"Intelligente Textbausteine verwalten",
		{
			"snippet", "snippets", "template", "templates", "macro",
			"сниппет", "сниппеты", "шаблон", "текст",
			"textbaustein", "vorlage",
		},
	},
	{
		PaletteQuickActionKind::DeveloperInspectorClipboard,
		"Developer Inspector (Clipboard)",
		"Инспектор разработчика (буфер обмена)",
		"Entwickler-Inspektor (Zwischenablage)",
		{
			"dev", "developer", "inspector", "json", "jwt", "base64", "hex", "epoch", "unix", "clipboard",
			"инспектор", "разработ", "токен", "буфер", "время",
			"entwickler", "inspektor", "zwischenablage",
		},
	},
	{
		PaletteQuickActionKind::Bookmarks,
		"Local Bookmarks (★)",
		"Локальные закладки (★)",
		"Lokale Lesezeichen (★)",
		{
			"bookmark", "bookmarks", "star", "saved",
			"заклад", "закладка", "закладки", "избран",
			"lesezeichen", "favorit", "gespeichert",
		},
	},
	{
		PaletteQuickActionKind::SpamAndShadowban,
		"Manage Shadowbans & Spam Rules",
		"Теневые баны и фильтры спама",
		"Shadowbans & Spam-Regeln verwalten",
		{
			"filter", "filters", "shadowban", "spam", "rule", "rules",
			"фильтр", "фильтры", "спам", "теневой", "бан", "правил",
			"regel", "regeln",
		},
	},
	{
		PaletteQuickActionKind::MathEvaluator,
		"Math & Expression Evaluator",
		"Калькулятор и вычисление выражений",
		"Mathe- & Ausdrucksrechner",
		{
			"math", "calc", "calculator", "eval", "expression",
			"кальк", "калькулятор", "матем", "вычисл", "выраж",
			"mathe", "rechner", "taschenrechner", "ausdruck", "berechnen",
		},
	},
	{
		PaletteQuickActionKind::DeviceModel,
		"Session Device Name",
		"Имя устройства сессии",
		"Gerätename der Sitzung",
		{
			"device", "model", "session",
			"устройств", "модель", "сесси",
			"gerät", "geraet", "modell", "sitzung",
		},
	},
	{
		PaletteQuickActionKind::BackupRestore,
		"Backup & Restore (.sparkbackup.json)",
		"Резервное копирование и восстановление (.sparkbackup.json)",
		"Sicherung & Wiederherstellung (.sparkbackup.json)",
		{
			"backup", "restore", "export", "import", "json",
			"бэкап", "резерв", "копи", "восстанов", "экспорт", "импорт",
			"sicherung", "wiederherstellung",
		},
	},
	{
		PaletteQuickActionKind::RadarFeed,
		"Mention & Keyword Radar",
		"Радар упоминаний и ключевых слов",
		"Erwähnungs- & Stichwort-Radar",
		{
			"radar", "mention", "mentions", "keyword",
			"радар", "упомин", "ключев", "слов",
			"erwähnung", "stichwort",
		},
	},
	{
		PaletteQuickActionKind::AudioMiniPlayer,
		"Toggle Floating Audio Mini-Player",
		"Переключить плавающий аудио мини-плеер",
		"Schwebenden Audio-Mini-Player umschalten",
		{
			"mini", "player", "audio", "music", "voice",
			"плеер", "мини", "аудио", "музык", "голос",
			"musik", "sprache",
		},
	},
	{
		PaletteQuickActionKind::AppearanceMaterial,
		"Window Material & Monospace Font",
		"Материал окна и моноширинный шрифт",
		"Fenstermaterial & Festbreitenschrift",
		{
			"mica", "acrylic", "material", "backdrop", "font", "mono", "monospace",
			"шрифт", "моно", "материал", "окн", "фон", "акрил",
			"schrift", "schriftart", "fenster", "hintergrund",
		},
	},
	{
		PaletteQuickActionKind::TileTwoPanes,
		"Tile Chat Windows (2-Pane Split)",
		"Разделить окна чатов (2 панели)",
		"Chat-Fenster anordnen (2-fach geteilt)",
		{
			"tile", "split", "pane", "2-pane",
			"окн", "окна", "панел", "раздел", "плитк",
			"fenster", "teilen", "kachel", "2-fach",
		},
	},
	{
		PaletteQuickActionKind::TileThreePanes,
		"Tile Chat Windows (3-Pane Split)",
		"Разделить окна чатов (3 панели)",
		"Chat-Fenster anordnen (3-fach geteilt)",
		{
			"tile", "split", "pane", "3-pane",
			"окн", "окна", "панел", "раздел", "плитк",
			"fenster", "teilen", "kachel", "3-fach",
		},
	},
};

[[nodiscard]] QString ConvertEnToRuLayout(const QString &inputLower) {
	QString out;
	out.reserve(inputLower.size());
	for (const QChar ch : inputLower) {
		switch (ch.unicode()) {
		case 'q': out.append(QChar(0x0439)); break; // й
		case 'w': out.append(QChar(0x0446)); break; // ц
		case 'e': out.append(QChar(0x0443)); break; // у
		case 'r': out.append(QChar(0x043A)); break; // к
		case 't': out.append(QChar(0x0435)); break; // е
		case 'y': out.append(QChar(0x043D)); break; // н
		case 'u': out.append(QChar(0x0433)); break; // г
		case 'i': out.append(QChar(0x0448)); break; // ш
		case 'o': out.append(QChar(0x0449)); break; // щ
		case 'p': out.append(QChar(0x0437)); break; // з
		case '[': out.append(QChar(0x0445)); break; // х
		case ']': out.append(QChar(0x044A)); break; // ъ
		case 'a': out.append(QChar(0x0444)); break; // ф
		case 's': out.append(QChar(0x044B)); break; // ы
		case 'd': out.append(QChar(0x0432)); break; // в
		case 'f': out.append(QChar(0x0430)); break; // а
		case 'g': out.append(QChar(0x043F)); break; // п
		case 'h': out.append(QChar(0x0440)); break; // р
		case 'j': out.append(QChar(0x043E)); break; // о
		case 'k': out.append(QChar(0x043B)); break; // л
		case 'l': out.append(QChar(0x0434)); break; // д
		case ';': out.append(QChar(0x0436)); break; // ж
		case '\'': out.append(QChar(0x044D)); break; // э
		case 'z': out.append(QChar(0x044F)); break; // я
		case 'x': out.append(QChar(0x0447)); break; // ч
		case 'c': out.append(QChar(0x0441)); break; // с
		case 'v': out.append(QChar(0x043C)); break; // м
		case 'b': out.append(QChar(0x0438)); break; // и
		case 'n': out.append(QChar(0x0442)); break; // т
		case 'm': out.append(QChar(0x044C)); break; // ь
		case ',': out.append(QChar(0x0431)); break; // б
		case '.': out.append(QChar(0x044E)); break; // ю
		case '`': out.append(QChar(0x0451)); break; // ё
		default: out.append(ch); break;
		}
	}
	return out;
}

[[nodiscard]] QString ConvertRuToEnLayout(const QString &inputLower) {
	QString out;
	out.reserve(inputLower.size());
	for (const QChar ch : inputLower) {
		switch (ch.unicode()) {
		case 0x0439: out.append(QLatin1Char('q')); break; // й
		case 0x0446: out.append(QLatin1Char('w')); break; // ц
		case 0x0443: out.append(QLatin1Char('e')); break; // у
		case 0x043A: out.append(QLatin1Char('r')); break; // к
		case 0x0435: out.append(QLatin1Char('t')); break; // е
		case 0x043D: out.append(QLatin1Char('y')); break; // н
		case 0x0433: out.append(QLatin1Char('u')); break; // г
		case 0x0448: out.append(QLatin1Char('i')); break; // ш
		case 0x0449: out.append(QLatin1Char('o')); break; // щ
		case 0x0437: out.append(QLatin1Char('p')); break; // з
		case 0x0445: out.append(QLatin1Char('[')); break; // х
		case 0x044A: out.append(QLatin1Char(']')); break; // ъ
		case 0x0444: out.append(QLatin1Char('a')); break; // ф
		case 0x044B: out.append(QLatin1Char('s')); break; // ы
		case 0x0432: out.append(QLatin1Char('d')); break; // в
		case 0x0430: out.append(QLatin1Char('f')); break; // а
		case 0x043F: out.append(QLatin1Char('g')); break; // п
		case 0x0440: out.append(QLatin1Char('h')); break; // р
		case 0x043E: out.append(QLatin1Char('j')); break; // о
		case 0x043B: out.append(QLatin1Char('k')); break; // л
		case 0x0434: out.append(QLatin1Char('l')); break; // д
		case 0x0436: out.append(QLatin1Char(';')); break; // ж
		case 0x044D: out.append(QLatin1Char('\'')); break; // э
		case 0x044F: out.append(QLatin1Char('z')); break; // я
		case 0x0447: out.append(QLatin1Char('x')); break; // ч
		case 0x0441: out.append(QLatin1Char('c')); break; // с
		case 0x043C: out.append(QLatin1Char('v')); break; // м
		case 0x0438: out.append(QLatin1Char('b')); break; // и
		case 0x0442: out.append(QLatin1Char('n')); break; // т
		case 0x044C: out.append(QLatin1Char('m')); break; // ь
		case 0x0431: out.append(QLatin1Char(',')); break; // б
		case 0x044E: out.append(QLatin1Char('.')); break; // ю
		case 0x0451: out.append(QLatin1Char('`')); break; // ё
		default: out.append(ch); break;
		}
	}
	return out;
}

[[nodiscard]] QStringList BuildLayoutVariants(const QString &query) {
	const auto lower = query.trimmed().toLower();
	QStringList variants;
	if (lower.isEmpty()) {
		return variants;
	}
	variants.push_back(lower);
	const auto enToRu = ConvertEnToRuLayout(lower);
	if (enToRu != lower) {
		variants.push_back(enToRu);
	}
	const auto ruToEn = ConvertRuToEnLayout(lower);
	if (ruToEn != lower && !variants.contains(ruToEn)) {
		variants.push_back(ruToEn);
	}
	return variants;
}

[[nodiscard]] int FuzzyMatchScoreLower(
		const QString &haystackLower,
		const QString &needleLower) {
	if (needleLower.isEmpty()) {
		return 100;
	}
	if (haystackLower.isEmpty()) {
		return -1;
	}
	if (haystackLower.contains(needleLower)) {
		return 1000
			+ (haystackLower.startsWith(needleLower) ? 500 : 0)
			- std::min(400, int(haystackLower.size() - needleLower.size()));
	}
	const auto parts = needleLower.split(QLatin1Char(' '), Qt::SkipEmptyParts);
	if (parts.size() > 1) {
		auto allMatched = true;
		for (const auto &part : parts) {
			if (!haystackLower.contains(part)) {
				allMatched = false;
				break;
			}
		}
		if (allMatched) {
			return 750;
		}
	}
	QString compactNeedle;
	compactNeedle.reserve(needleLower.size());
	for (const QChar ch : needleLower) {
		if (!ch.isSpace()) {
			compactNeedle.append(ch);
		}
	}
	if (compactNeedle.size() < 3) {
		return -1;
	}
	int hi = 0;
	int ni = 0;
	int firstMatch = -1;
	int lastMatch = -1;
	int consecutive = 0;
	int boundaryHits = 0;
	while (hi < haystackLower.size() && ni < compactNeedle.size()) {
		if (haystackLower[hi] == compactNeedle[ni]) {
			if (firstMatch < 0) {
				firstMatch = hi;
			}
			if (lastMatch >= 0 && hi == lastMatch + 1) {
				++consecutive;
			}
			if (hi == 0 || !haystackLower[hi - 1].isLetterOrNumber()) {
				++boundaryHits;
			}
			lastMatch = hi;
			++ni;
		}
		++hi;
	}
	if (ni < compactNeedle.size()) {
		return -1;
	}
	const int span = lastMatch - firstMatch + 1;
	if (span > compactNeedle.size() * 4 + 6) {
		return -1;
	}
	return 200 + consecutive * 40 + boundaryHits * 35 - span;
}

[[nodiscard]] int BestQueryMatchScore(
		const QString &haystack,
		const QString &rawQuery) {
	const auto lower = haystack.toLower();
	int best = -1;
	for (const auto &variant : BuildLayoutVariants(rawQuery)) {
		best = std::max(best, FuzzyMatchScoreLower(lower, variant));
	}
	return best;
}

[[nodiscard]] int ScoreQuickAction(
		const PaletteQuickAction &entry,
		const QString &trimmedQuery) {
	if (trimmedQuery.isEmpty()) {
		return 100;
	}
	if (trimmedQuery.size() < 2) {
		return -1;
	}
	const auto localizedTitle = Spark::Tr(entry.en, entry.ru, entry.de);
	int best = BestQueryMatchScore(localizedTitle, trimmedQuery);
	const auto variants = BuildLayoutVariants(trimmedQuery);
	for (const auto *raw : entry.keywords) {
		const auto kw = QString::fromUtf8(raw);
		best = std::max(best, BestQueryMatchScore(kw, trimmedQuery));
		for (const auto &v : variants) {
			if (v.contains(kw)) {
				best = std::max(best, 800);
			}
		}
	}
	return best;
}

[[nodiscard]] AccountId ResolveAccountForWidget(QWidget *widget) {
	if (const auto window = ResolveWindowController(widget)) {
		if (const auto session = window->maybeSession()) {
			return static_cast<AccountId>(session->userId().bare);
		}
	}
	return host().activeAccountId();
}

void ShowBoxOnWidget(
		QWidget *parent,
		object_ptr<::Ui::BoxContent> content) {
	if (const auto sessionController = ResolveSessionController(parent)) {
		sessionController->show(
			std::move(content),
			::Ui::LayerOption::KeepOther);
	} else if (const auto window = ResolveWindowController(parent)) {
		window->show(std::move(content), ::Ui::LayerOption::KeepOther);
	} else {
		::Ui::show(std::move(content), ::Ui::LayerOption::KeepOther);
	}
}

using StreamStarter = Fn<Ai::RequestHandle(Ai::TextDone, Ai::TokenDone)>;

void ShowSparkStreamingBox(
		Window::SessionController *controller,
		QWidget *fallbackParent,
		const QString &title,
		const QString &initialPlaceholder,
		StreamStarter startRequest,
		const QString &applyButtonLabel = {},
		Fn<void(QString)> applyAction = nullptr) {
	if (SparkSettings::streamerMode() || !startRequest) {
		return;
	}
	auto box = Box([=](not_null<::Ui::GenericBox*> box) {
		struct StreamState {
			QString accumulated;
			QString finalResult;
			Ai::RequestHandle request;
			bool finished = false;
			~StreamState() {
				Ai::Engine::cancel(request);
			}
		};
		const auto state = box->lifetime().make_state<StreamState>();

		box->setTitle(rpl::single(title));
		box->setWidth(st::boxWideWidth);
		box->showLoading(true);

		const auto output = box->addRow(
			object_ptr<::Ui::FlatLabel>(
				box,
				initialPlaceholder,
				st::boxLabel));
		output->setSelectable(true);
		output->setDoubleClickSelectsParagraph(true);

		box->addLeftButton(
			Spark::TrValue("Copy", "Копировать", "Kopieren"),
			[=] {
				const auto textToCopy = (!state->finalResult.isEmpty()
					? state->finalResult
					: state->accumulated).trimmed();
				if (textToCopy.isEmpty()) {
					box->showToast(Spark::Tr(
						"Nothing to copy yet.",
						"Пока нечего копировать.",
						"Noch nichts zum Kopieren vorhanden."));
					return;
				}
				QGuiApplication::clipboard()->setText(textToCopy);
				box->showToast(Spark::Tr(
					"Copied to clipboard.",
					"Скопировано в буфер обмена.",
					"In die Zwischenablage kopiert."));
			});

		if (applyAction && !applyButtonLabel.isEmpty()) {
			box->addButton(rpl::single(applyButtonLabel), [=] {
				const auto generated = (!state->finalResult.isEmpty()
					? state->finalResult
					: state->accumulated).trimmed();
				if (generated.isEmpty()) {
					box->showToast(Spark::Tr(
						"Wait for Spark AI to finish generating.",
						"Дождитесь завершения генерации Spark AI.",
						"Warte, bis Spark AI die Generierung abgeschlossen hat."));
					return;
				}
				applyAction(generated);
				box->closeBox();
			});
		}

		box->addButton(
			Spark::TrValue("Close", "Закрыть", "Schließen"),
			[=] {
				box->closeBox();
			});

		state->request = startRequest(
			[=](QString text, QString error) {
				crl::on_main(box, [=] {
					state->finished = true;
					box->showLoading(false);
					if (!error.isEmpty()) {
						output->setText(error);
						return;
					}
					state->finalResult = text.trimmed();
					const auto shown = !state->finalResult.isEmpty()
						? state->finalResult
						: state->accumulated.trimmed();
					output->setText(shown.isEmpty()
						? Spark::Tr(
							"No output returned.",
							"Ответ пуст.",
							"Keine Ausgabe erhalten.")
						: shown);
				});
			},
			[=](QString chunk) {
				crl::on_main(box, [=] {
					if (state->finished || chunk.isEmpty()) {
						return;
					}
					state->accumulated += chunk;
					const auto live = state->accumulated.trimmed();
					if (!live.isEmpty()) {
						output->setText(live);
					}
				});
			});
	});

	if (controller) {
		controller->show(std::move(box), ::Ui::LayerOption::KeepOther);
	} else {
		ShowBoxOnWidget(fallbackParent, std::move(box));
	}
}

void ShowStaticTextBox(
		QWidget *parent,
		const QString &title,
		const QString &text,
		const QString &applyButtonLabel = {},
		Fn<void(QString)> applyAction = nullptr) {
	if (SparkSettings::streamerMode()) {
		return;
	}
	auto box = Box([=](not_null<::Ui::GenericBox*> box) {
		box->setTitle(rpl::single(title));
		box->setWidth(st::boxWideWidth);

		const auto output = box->addRow(
			object_ptr<::Ui::FlatLabel>(box, text, st::boxLabel));
		output->setSelectable(true);
		output->setDoubleClickSelectsParagraph(true);

		box->addLeftButton(
			Spark::TrValue("Copy", "Копировать", "Kopieren"),
			[=] {
				if (text.trimmed().isEmpty()) {
					return;
				}
				QGuiApplication::clipboard()->setText(text);
				box->showToast(Spark::Tr(
					"Copied to clipboard.",
					"Скопировано в буфер обмена.",
					"In die Zwischenablage kopiert."));
			});

		if (applyAction && !applyButtonLabel.isEmpty()) {
			box->addButton(rpl::single(applyButtonLabel), [=] {
				applyAction(text);
				box->closeBox();
			});
		}

		box->addButton(
			Spark::TrValue("Close", "Закрыть", "Schließen"),
			[=] {
				box->closeBox();
			});
	});
	ShowBoxOnWidget(parent, std::move(box));
}

[[nodiscard]] QString ExtractMessageOrGroupText(not_null<HistoryItem*> item) {
	const auto direct = item->originalText().text.trimmed();
	if (!direct.isEmpty()) {
		return direct;
	}
	if (const auto group = item->history()->owner().groups().find(item)) {
		const auto groupText = ::HistoryGroupText(group).rich.text.trimmed();
		if (!groupText.isEmpty()) {
			return groupText;
		}
	}
	return {};
}

struct ConversationContext {
	QString replyContext;
	QString recentTranscript;

	[[nodiscard]] bool empty() const {
		return replyContext.isEmpty() && recentTranscript.isEmpty();
	}

	[[nodiscard]] QString formattedBlock() const {
		QStringList parts;
		if (!replyContext.isEmpty()) {
			parts.push_back(replyContext);
		}
		if (!recentTranscript.isEmpty()) {
			parts.push_back(QStringLiteral("Recent chat messages:\n%1")
				.arg(recentTranscript));
		}
		return parts.join(QStringLiteral("\n\n"));
	}
};

[[nodiscard]] ConversationContext BuildConversationContext(
		Window::SessionController *controller,
		PeerId peerId,
		TopicRootId topicRootId,
		int maxRecent = 8) {
	ConversationContext ctx;
	if (!controller) {
		return ctx;
	}
	auto &session = controller->session();
	auto effectivePeer = peerId;
	auto effectiveTopic = topicRootId;
	if (!effectivePeer) {
		const auto active = controller->activeChatCurrent();
		if (const auto p = active.peer()) {
			effectivePeer = static_cast<PeerId>(p->id.value);
		}
		if (const auto t = active.topic()) {
			effectiveTopic = static_cast<TopicRootId>(t->rootId().bare);
		}
	}
	if (!effectivePeer) {
		return ctx;
	}
	const auto history = session.data().historyLoaded(
		::PeerId(static_cast<uint64>(effectivePeer)));
	if (!history) {
		return ctx;
	}
	if (const auto draft = history->localDraft(
			::MsgId(static_cast<int64>(effectiveTopic)),
			::PeerId())) {
		if (draft->reply.messageId) {
			if (const auto replyItem = session.data().message(
					draft->reply.messageId)) {
				const auto replyText = ExtractMessageOrGroupText(replyItem)
					.simplified()
					.left(300);
				if (!replyText.isEmpty()) {
					ctx.replyContext = QStringLiteral("Replying to %1: %2")
						.arg(replyItem->from()->name(), replyText);
				}
			}
		}
	}

	QStringList recent;
	recent.reserve(maxRecent);
	for (auto bIt = history->blocks.rbegin();
			bIt != history->blocks.rend() && recent.size() < maxRecent;
			++bIt) {
		const auto &block = *bIt;
		if (!block) {
			continue;
		}
		for (auto mIt = block->messages.rbegin();
				mIt != block->messages.rend() && recent.size() < maxRecent;
				++mIt) {
			const auto &view = *mIt;
			if (!view) {
				continue;
			}
			HistoryItem *item = view->data();
			if (!item || !item->isRegular() || item->isSparkDeleted()) {
				continue;
			}
			const auto itemTopic = static_cast<TopicRootId>(
				item->topicRootId().bare);
			if (effectiveTopic != kNoTopic && itemTopic != effectiveTopic) {
				continue;
			}
			const auto text = ExtractMessageOrGroupText(item)
				.simplified()
				.left(220);
			if (text.isEmpty()) {
				continue;
			}
			recent.push_back(QStringLiteral("%1: %2")
				.arg(item->from()->name(), text));
		}
	}
	std::reverse(recent.begin(), recent.end());
	ctx.recentTranscript = recent.join(QLatin1Char('\n'));
	return ctx;
}

void EnrichSnapshotsWithSpeakerNames(
		Window::SessionController *controller,
		QVector<MessageSnapshot> &snapshots) {
	if (!controller || snapshots.isEmpty()) {
		return;
	}
	auto &data = controller->session().data();
	for (auto &snap : snapshots) {
		QString speaker;
		if (const auto item = data.message(
				::PeerId(static_cast<uint64>(snap.peerId)),
				::MsgId(static_cast<int64>(snap.msgId)))) {
			speaker = item->from()->name();
		} else if (snap.senderId != 0) {
			if (const auto senderPeer = data.peerLoaded(
					::PeerId(static_cast<uint64>(snap.senderId)))) {
				speaker = senderPeer->name();
			}
		}
		if (!speaker.isEmpty()) {
			const auto prefix = speaker + QStringLiteral(": ");
			if (!snap.textPlain.startsWith(prefix)) {
				snap.textPlain = prefix + snap.textPlain;
			}
		}
	}
}

[[nodiscard]] Ai::RequestHandle StartContextAwareRewrite(
		AccountId accountId,
		const QString &draft,
		const QString &toneInstruction,
		const ConversationContext &context,
		Ai::TextDone done,
		Ai::TokenDone token) {
	if (context.empty()) {
		return Ai::Engine::instance().requestRewrite(
			accountId,
			draft,
			toneInstruction,
			std::move(done),
			std::move(token));
	}
	const auto sysPrompt = QStringLiteral(
		"You rewrite ONLY the user's draft chat message on-device without changing "
		"its intent. Use the conversation context only to understand references and "
		"tone. Rewrite the draft in a %1 tone, keeping the original language, facts, "
		"links, and emoji. Output ONLY the rewritten draft text without speaker "
		"names, explanations, or quotes.")
		.arg(toneInstruction.trimmed().isEmpty()
			? QStringLiteral("clear and professional")
			: toneInstruction.trimmed());
	const auto userPrompt = QStringLiteral("%1\n\nDraft to rewrite:\n%2")
		.arg(context.formattedBlock(), draft);
	return Ai::Engine::instance().requestPrompt(
		accountId,
		sysPrompt,
		userPrompt,
		std::move(done),
		std::move(token));
}

void ShowAskSparkAiBox(
		not_null<Window::SessionController*> controller,
		Fn<QString()> readDraft,
		Fn<void(QString)> applyDraft,
		PeerId peerId = 0,
		TopicRootId topicRootId = kNoTopic) {
	if (SparkSettings::streamerMode()) {
		return;
	}
	const auto accountId = static_cast<AccountId>(
		controller->session().userId().bare);
	const auto controllerWeak = base::make_weak(controller.get());

	controller->show(Box([=](not_null<::Ui::GenericBox*> box) {
		struct AskState {
			QString accumulated;
			QString finalResult;
			Ai::RequestHandle request;
			bool running = false;
			~AskState() {
				Ai::Engine::cancel(request);
			}
		};
		const auto state = box->lifetime().make_state<AskState>();

		box->setTitle(Spark::TrValue(
			"Ask Spark AI",
			"Спросить Spark AI",
			"Spark AI fragen"));
		box->setWidth(st::boxWideWidth);

		const auto promptInput = box->addRow(
			object_ptr<::Ui::InputField>(
				box,
				st::defaultInputField,
				::Ui::InputField::Mode::MultiLine,
				Spark::TrValue(
					"Ask anything or describe what to write...",
					"Спросите что угодно или опишите, что написать...",
					"Frage etwas oder beschreibe, was geschrieben werden soll..."),
				QString()));
		box->addSkip(st::boxLittleSkip);

		const auto output = box->addRow(
			object_ptr<::Ui::FlatLabel>(
				box,
				Spark::Tr(
					"Enter a prompt above and click Generate.",
					"Введите запрос выше и нажмите «Создать».",
					"Gib oben einen Prompt ein und klicke auf „Generieren“."),
				st::boxLabel));
		output->setSelectable(true);
		output->setDoubleClickSelectsParagraph(true);

		const auto runPrompt = [=] {
			const auto userPrompt = promptInput->getLastText().trimmed();
			if (userPrompt.isEmpty()) {
				box->showToast(Spark::Tr(
					"Enter a prompt first.",
					"Сначала введите запрос.",
					"Gib zuerst einen Prompt ein."));
				promptInput->setFocusFast();
				return;
			}
			Ai::Engine::cancel(state->request);
			state->accumulated.clear();
			state->finalResult.clear();
			state->running = true;
			box->showLoading(true);
			output->setText(Spark::Tr(
				"Generating locally...",
				"Локальная генерация...",
				"Lokale Generierung läuft..."));

			const auto draftContext = readDraft ? readDraft().trimmed() : QString();
			const auto convContext = BuildConversationContext(
				controllerWeak.get(),
				peerId,
				topicRootId);
			QStringList promptParts;
			promptParts.push_back(userPrompt);
			if (!convContext.empty()) {
				promptParts.push_back(convContext.formattedBlock());
			}
			if (!draftContext.isEmpty()) {
				promptParts.push_back(
					u"Current chat draft (if relevant):\n%1"_q.arg(draftContext));
			}
			auto fullUserPrompt = promptParts.join(u"\n\n"_q);

			state->request = Ai::Engine::instance().requestPrompt(
				accountId,
				u"You are Spark AI, a concise, helpful on-device assistant inside Telegram Desktop. Answer directly and clearly without filler."_q,
				std::move(fullUserPrompt),
				[=](QString text, QString error) {
					crl::on_main(box, [=] {
						state->running = false;
						box->showLoading(false);
						if (!error.isEmpty()) {
							output->setText(error);
							return;
						}
						state->finalResult = text.trimmed();
						const auto shown = !state->finalResult.isEmpty()
							? state->finalResult
							: state->accumulated.trimmed();
						output->setText(shown.isEmpty()
							? Spark::Tr(
								"No output returned.",
								"Ответ пуст.",
								"Keine Ausgabe erhalten.")
							: shown);
					});
				},
				[=](QString chunk) {
					crl::on_main(box, [=] {
						if (!state->running || chunk.isEmpty()) {
							return;
						}
						state->accumulated += chunk;
						const auto live = state->accumulated.trimmed();
						if (!live.isEmpty()) {
							output->setText(live);
						}
					});
				});
		};

		promptInput->submits(
		) | rpl::on_next([=](Qt::KeyboardModifiers) {
			runPrompt();
		}, box->lifetime());

		box->setFocusCallback([=] {
			promptInput->setFocusFast();
		});

		box->addLeftButton(
			Spark::TrValue("Copy", "Копировать", "Kopieren"),
			[=] {
				const auto textToCopy = (!state->finalResult.isEmpty()
					? state->finalResult
					: state->accumulated).trimmed();
				if (textToCopy.isEmpty()) {
					box->showToast(Spark::Tr(
						"Nothing to copy yet.",
						"Пока нечего копировать.",
						"Noch nichts zum Kopieren vorhanden."));
					return;
				}
				QGuiApplication::clipboard()->setText(textToCopy);
				box->showToast(Spark::Tr(
					"Copied to clipboard.",
					"Скопировано в буфер обмена.",
					"In die Zwischenablage kopiert."));
			});

		box->addButton(
			Spark::TrValue("Generate", "Создать", "Generieren"),
			runPrompt);

		if (applyDraft) {
			box->addButton(
				Spark::TrValue(
					"Insert into Draft",
					"Вставить в черновик",
					"In Entwurf einfügen"),
				[=] {
					const auto generated = (!state->finalResult.isEmpty()
						? state->finalResult
						: state->accumulated).trimmed();
					if (generated.isEmpty()) {
						box->showToast(Spark::Tr(
							"Generate a response first.",
							"Сначала сгенерируйте ответ.",
							"Generiere zuerst eine Antwort."));
						return;
					}
					const auto existing = readDraft ? readDraft() : QString();
					applyDraft(existing.trimmed().isEmpty()
						? generated
						: (existing + u"\n"_q + generated));
					if (const auto strong = controllerWeak.get()) {
						strong->showToast(Spark::Tr(
							"Inserted into draft.",
							"Вставлено в черновик.",
							"In den Entwurf eingefügt."));
					}
					box->closeBox();
				});
		}

		box->addButton(
			Spark::TrValue("Close", "Закрыть", "Schließen"),
			[=] {
				box->closeBox();
			});
	}), ::Ui::LayerOption::KeepOther);
}

[[nodiscard]] QString DocumentExtensionHint(not_null<DocumentData*> document) {
	const auto suffix = QFileInfo(document->filename()).suffix().trimmed().toLower();
	if (!suffix.isEmpty()) {
		return suffix;
	}
	const auto mime = document->mimeString().trimmed().toLower();
	if (mime.contains(u"ogg"_q) || mime.contains(u"opus"_q)) {
		return u"ogg"_q;
	} else if (mime.contains(u"mp4"_q) || mime.contains(u"m4a"_q)) {
		return u"mp4"_q;
	} else if (mime.contains(u"mpeg"_q) || mime.contains(u"mp3"_q)) {
		return u"mp3"_q;
	} else if (mime.contains(u"webm"_q)) {
		return u"webm"_q;
	} else if (mime.contains(u"wav"_q)) {
		return u"wav"_q;
	}
	return document->isVideoMessage() ? u"mp4"_q : u"ogg"_q;
}

[[nodiscard]] QString FormatDcWithRegion(int32 dcId) {
	switch (dcId) {
	case 1: return Spark::Tr("DC1 (Miami)", "DC1 (Майами)", "DC1 (Miami)");
	case 2: return Spark::Tr("DC2 (Amsterdam)", "DC2 (Амстердам)", "DC2 (Amsterdam)");
	case 3: return Spark::Tr("DC3 (Miami)", "DC3 (Майами)", "DC3 (Miami)");
	case 4: return Spark::Tr("DC4 (Amsterdam)", "DC4 (Амстердам)", "DC4 (Amsterdam)");
	case 5: return Spark::Tr("DC5 (Singapore)", "DC5 (Сингапур)", "DC5 (Singapur)");
	default:
		return (dcId > 0)
			? u"DC%1"_q.arg(dcId)
			: Spark::Tr("Unknown", "Неизвестно", "Unbekannt");
	}
}

[[nodiscard]] int32 ExtractDownloadLocationDc(const DownloadLocation &loc) {
	if (const auto storage = std::get_if<StorageFileLocation>(&loc.data)) {
		return storage->dcId();
	}
	return 0;
}

[[nodiscard]] QString EntityTypeName(EntityType type) {
	switch (type) {
	case EntityType::Url: return u"Url"_q;
	case EntityType::CustomUrl: return u"CustomUrl"_q;
	case EntityType::Email: return u"Email"_q;
	case EntityType::Hashtag: return u"Hashtag"_q;
	case EntityType::Cashtag: return u"Cashtag"_q;
	case EntityType::Mention: return u"Mention"_q;
	case EntityType::MentionName: return u"MentionName"_q;
	case EntityType::CustomEmoji: return u"CustomEmoji"_q;
	case EntityType::BotCommand: return u"BotCommand"_q;
	case EntityType::MediaTimestamp: return u"MediaTimestamp"_q;
	case EntityType::Colorized: return u"Colorized"_q;
	case EntityType::Phone: return u"Phone"_q;
	case EntityType::BankCard: return u"BankCard"_q;
	case EntityType::TonAddress: return u"TonAddress"_q;
	case EntityType::Bold: return u"Bold"_q;
	case EntityType::Semibold: return u"Semibold"_q;
	case EntityType::Italic: return u"Italic"_q;
	case EntityType::Underline: return u"Underline"_q;
	case EntityType::StrikeOut: return u"StrikeOut"_q;
	case EntityType::Code: return u"Code"_q;
	case EntityType::Pre: return u"Pre"_q;
	case EntityType::Blockquote: return u"Blockquote"_q;
	case EntityType::Spoiler: return u"Spoiler"_q;
	case EntityType::Subscript: return u"Subscript"_q;
	case EntityType::Superscript: return u"Superscript"_q;
	case EntityType::Marked: return u"Marked"_q;
	case EntityType::FormattedDate: return u"FormattedDate"_q;
	case EntityType::Invalid: break;
	}
	return u"Other"_q;
}

[[nodiscard]] QString FormatTimestampValue(TimeId unixTime) {
	if (unixTime <= 0) {
		return {};
	}
	const auto parsed = base::unixtime::parse(unixTime);
	return u"%1 (unix: %2)"_q
		.arg(parsed.toString(u"yyyy-MM-dd HH:mm:ss"_q))
		.arg(unixTime);
}

#else

void TextResult(QWidget *parent, const QString &title, const QString &text) {
	if (!parent) {
		return;
	}
	const auto box = new QDialog(parent);
	box->setAttribute(Qt::WA_DeleteOnClose);
	box->setProperty("sparkSensitiveOverlay", true);
	box->setWindowTitle(title);
	box->resize(parent->size());
	const auto layout = new QVBoxLayout(box);
	const auto output = new QTextBrowser(box);
	output->setOpenExternalLinks(false);
	output->setOpenLinks(false);
	output->setPlainText(text);
	layout->addWidget(output);
	const auto copy = new QPushButton(
		Spark::Tr("Copy result", "Копировать результат", "Ergebnis kopieren"),
		box);
	layout->addWidget(copy);
	QObject::connect(copy, &QPushButton::clicked, box, [text] {
		QApplication::clipboard()->setText(text);
	});
	const auto close = new QPushButton(
		Spark::Tr("Close", "Закрыть", "Schließen"),
		box);
	layout->addWidget(close);
	QObject::connect(close, &QPushButton::clicked, box, &QDialog::close);
	box->show();
	box->raise();
}

#endif

void DraftResult(
		QPointer<QWidget> window,
		AccountId accountId,
		PeerId peerId,
		TopicRootId topicRootId,
		QString original,
		QString result,
		QString error) {
	if (!hasHost(accountId) || SparkSettings::streamerMode()) {
		return;
	}
	auto &owner = host(accountId);
	if (!error.isEmpty()) {
		owner.showToast(error);
		return;
	}
	if (owner.activePeerId() == peerId
		&& owner.activeTopicRootId() == topicRootId
		&& owner.composerText() == original) {
		owner.setComposerText(result);
		if (owner.composerText() == result) {
			owner.showToast(Spark::Tr(
				"Draft updated by Spark AI.",
				"Черновик обновлён Spark AI.",
				"Entwurf von Spark AI aktualisiert."));
			return;
		}
	}
#if defined(SPARK_DESKTOP_BUILD)
	ShowStaticTextBox(
		window ? window.data() : owner.mainWindow(),
		Spark::Tr(
			"Spark AI Draft Result",
			"Результат Spark AI",
			"Spark-AI-Entwurfsergebnis"),
		result,
		Spark::Tr("Replace Draft", "Заменить черновик", "Entwurf ersetzen"),
		[accountId](QString updated) {
			if (hasHost(accountId)) {
				host(accountId).setComposerText(updated);
			}
		});
#else
	TextResult(
		window ? window.data() : owner.mainWindow(),
		Spark::Tr(
			"Spark local AI — draft preserved",
			"Spark AI — черновик сохранён",
			"Spark Lokale KI — Entwurf erhalten"),
		result);
#endif
}

} // namespace

StreamerModeController::StreamerModeController(QWidget *mainWindow)
	: QObject(mainWindow), _mainWindow(mainWindow) {
}

StreamerModeController::~StreamerModeController() {
	Ai::Engine::cancel(_composerRequest);
}

bool StreamerModeController::streamerActive() const noexcept {
	return SparkSettings::streamerMode();
}

void StreamerModeController::showPalette() {
	if (!streamerActive()) {
#if defined(SPARK_DESKTOP_BUILD)
		CommandPaletteBox::Show(
			_mainWindow,
			ResolveAccountForWidget(_mainWindow));
#else
		CommandPaletteBox::Show(_mainWindow);
#endif
	}
}

void StreamerModeController::toggleStreamer() {
	const auto active = !SparkSettings::streamerMode();
	Ai::Engine::cancel(_composerRequest);
	SparkSettings::setStreamerMode(active);
	privacyModeChanged(active);
	if (active) {
		AntiDeleteController::instance().purgeAll();
	}
	host().blurSensitiveChats(active);
	host().setSparkMenusVisible(!active);
	host().setStreamerOverlaysVisible(active);
	host().clearDeletedBadges();
}

void StreamerModeController::translateDraft() {
	if (streamerActive() || !_mainWindow) {
		return;
	}
#if defined(SPARK_DESKTOP_BUILD)
	const auto accountId = ResolveAccountForWidget(_mainWindow);
#else
	const auto accountId = host().activeAccountId();
#endif
	if (!accountId || !hasHost(accountId)) {
		return;
	}
	auto &owner = host(accountId);
	const auto peerId = owner.activePeerId();
	const auto topic = owner.activeTopicRootId();
	const auto original = owner.composerText();
	if (original.trimmed().isEmpty()) {
		return;
	}
	Ai::Engine::cancel(_composerRequest);
#if defined(SPARK_DESKTOP_BUILD)
	if (const auto controller = ResolveSessionController(_mainWindow)) {
		const auto targetLang = EffectiveTargetLanguage();
		const auto displayLang = DisplayAiLanguageName(targetLang);
		ShowSparkStreamingBox(
			controller,
			_mainWindow,
			Spark::Tr(
				"Translate Draft to %1",
				"Перевод черновика (%1)",
				"Entwurf übersetzen (%1)").arg(displayLang),
			Spark::Tr(
				"Translating draft locally...",
				"Локальный перевод черновика...",
				"Entwurf wird lokal übersetzt..."),
			[=](Ai::TextDone done, Ai::TokenDone token) {
				return Ai::Engine::instance().requestTranslation(
					accountId,
					original,
					targetLang,
					std::move(done),
					std::move(token));
			},
			Spark::Tr("Replace Draft", "Заменить черновик", "Entwurf ersetzen"),
			[accountId](QString updated) {
				if (hasHost(accountId)) {
					host(accountId).setComposerText(updated);
					host(accountId).showToast(Spark::Tr(
						"Draft replaced.",
						"Черновик заменён.",
						"Entwurf ersetzt."));
				}
			});
		return;
	}
#endif
	const auto window = _mainWindow;
	_composerRequest = Ai::Engine::instance().requestTranslation(
		accountId,
		original,
		EffectiveTargetLanguage(),
		[window, accountId, peerId, topic, original](
				QString result,
				QString error) {
			DraftResult(
				window,
				accountId,
				peerId,
				topic,
				original,
				std::move(result),
				std::move(error));
		});
	owner.showToast(Spark::Tr(
		"Local translation started.",
		"Локальный перевод запущен.",
		"Lokale Übersetzung gestartet."));
}

void StreamerModeController::rewriteDraft() {
	if (streamerActive() || !_mainWindow) {
		return;
	}
#if defined(SPARK_DESKTOP_BUILD)
	const auto accountId = ResolveAccountForWidget(_mainWindow);
#else
	const auto accountId = host().activeAccountId();
#endif
	if (!accountId || !hasHost(accountId)) {
		return;
	}
	auto &owner = host(accountId);
	const auto peerId = owner.activePeerId();
	const auto topic = owner.activeTopicRootId();
	const auto original = owner.composerText();
	if (original.trimmed().isEmpty()) {
		return;
	}
	Ai::Engine::cancel(_composerRequest);
#if defined(SPARK_DESKTOP_BUILD)
	if (const auto controller = ResolveSessionController(_mainWindow)) {
		const auto convContext = BuildConversationContext(
			controller,
			peerId,
			topic);
		ShowSparkStreamingBox(
			controller,
			_mainWindow,
			Spark::Tr("Rewrite Draft", "Переписать черновик", "Entwurf umschreiben"),
			Spark::Tr(
				"Rewriting draft locally...",
				"Локальное переписывание черновика...",
				"Entwurf wird lokal umgeschrieben..."),
			[=](Ai::TextDone done, Ai::TokenDone token) {
				return StartContextAwareRewrite(
					accountId,
					original,
					u"clear and professional"_q,
					convContext,
					std::move(done),
					std::move(token));
			},
			Spark::Tr("Replace Draft", "Заменить черновик", "Entwurf ersetzen"),
			[accountId](QString updated) {
				if (hasHost(accountId)) {
					host(accountId).setComposerText(updated);
					host(accountId).showToast(Spark::Tr(
						"Draft replaced.",
						"Черновик заменён.",
						"Entwurf ersetzt."));
				}
			});
		return;
	}
#endif
	const auto window = _mainWindow;
	_composerRequest = Ai::Engine::instance().requestRewrite(
		accountId,
		original,
		QStringLiteral("clear and professional"),
		[window, accountId, peerId, topic, original](
				QString result,
				QString error) {
			DraftResult(
				window,
				accountId,
				peerId,
				topic,
				original,
				std::move(result),
				std::move(error));
		});
	owner.showToast(Spark::Tr(
		"Local rewrite started.",
		"Локальное переписывание запущено.",
		"Lokale Umformulierung gestartet."));
}

void registerSparkHotkeys(QWidget *mainWindow) {
	if (!mainWindow || mainWindow->property("sparkHotkeysInstalled").toBool()) {
		return;
	}
	mainWindow->setProperty("sparkHotkeysInstalled", true);
	const auto controller = new StreamerModeController(mainWindow);
	const auto bind = [&](
			const QString &keys,
			void (StreamerModeController::*action)()) {
		const auto shortcut = new QShortcut(QKeySequence(keys), mainWindow);
		shortcut->setContext(Qt::WindowShortcut);
		QObject::connect(
			shortcut,
			&QShortcut::activated,
			controller,
			[controller, action] { (controller->*action)(); });
	};
	bind(QStringLiteral("Ctrl+K"), &StreamerModeController::showPalette);
	bind(QStringLiteral("Ctrl+Shift+H"), &StreamerModeController::toggleStreamer);
	bind(QStringLiteral("Ctrl+Shift+T"), &StreamerModeController::translateDraft);
	bind(QStringLiteral("Ctrl+Shift+R"), &StreamerModeController::rewriteDraft);
}

#if defined(SPARK_DESKTOP_BUILD)
class CommandPaletteBox::DesktopPrivate {
public:
	static constexpr int kMaxRows = 28;
	struct Row {
		rpl::variable<QString> text;
		std::function<void()> action;
		::Ui::SlideWrap<::Ui::VerticalLayout> *wrap = nullptr;
		Settings::Button *button = nullptr;
	};
	std::vector<std::unique_ptr<Row>> rows;
	int selectedIndex = -1;
	int visibleCount = 0;
	Fn<void()> updateSelection;
	Fn<bool()> activateSelected;
	bool triedLayoutFallback = false;
	rpl::variable<QString> mathText;
	QString mathValue;
	::Ui::SlideWrap<::Ui::VerticalLayout> *mathWrap = nullptr;
	Fn<void(const QString &)> updateMath;
	rpl::variable<QString> hint{
		Spark::Tr(
			"Quick actions & local search",
			"Быстрые действия и локальный поиск",
			"Schnellaktionen & lokale Suche")
	};
	rpl::lifetime lifetime;

};
#endif

CommandPaletteBox::~CommandPaletteBox() {
	Ai::Engine::cancel(_searchRequest);
	Ai::Engine::cancel(_digestRequest);
}

void CommandPaletteBox::search(QString query) {
	Ai::Engine::cancel(_searchRequest);
	_query = query.trimmed();
#if defined(SPARK_DESKTOP_BUILD)
	if (_d) {
		_d->triedLayoutFallback = false;
	}
	if (_d && _d->updateMath) {
		_d->updateMath(_query);
	}
#endif
	if (_query.isEmpty()
		|| _query.startsWith(QLatin1Char('/'))
		|| _query.startsWith(QLatin1Char('='))) {
		applyHits({}, {});
		return;
	}
	applyHits({}, {});
	const auto guard = QPointer<CommandPaletteBox>(this);
	const auto expected = _query;
	_searchRequest = Ai::Engine::instance().requestSearch(
		_accountId,
		expected,
		kSearchLimit,
		0,
		[guard, expected](QVector<SearchHit> hits, QString error) {
			if (!guard || guard->_query != expected) {
				return;
			}
#if defined(SPARK_DESKTOP_BUILD)
			if (hits.isEmpty() && error.isEmpty()
				&& guard->_d && !guard->_d->triedLayoutFallback) {
				const auto variants = BuildLayoutVariants(expected);
				const auto lower = expected.toLower();
				for (const auto &variant : variants) {
					if (variant != lower) {
						guard->_d->triedLayoutFallback = true;
						guard->_searchRequest = Ai::Engine::instance().requestSearch(
							guard->_accountId,
							variant,
							kSearchLimit,
							0,
							[guard, expected](QVector<SearchHit> altHits, QString altError) {
								if (guard && guard->_query == expected) {
									guard->applyHits(altHits, altError);
								}
							});
						return;
					}
				}
			}
#endif
			guard->applyHits(hits, error);
		});
}

void CommandPaletteBox::digest() {
	Ai::Engine::cancel(_digestRequest);
	if (!_accountId || !hasHost(_accountId) || SparkSettings::streamerMode()) {
		return;
	}
	auto &owner = host(_accountId);
	const auto peerId = owner.activePeerId();
	if (!peerId) {
#if defined(SPARK_DESKTOP_BUILD)
		showToast(Spark::Tr(
			"Open a chat first to summarize messages.",
			"Сначала откройте чат для пересказа сообщений.",
			"Öffne zuerst einen Chat, um Nachrichten zusammenzufassen."));
#else
		owner.showToast(Spark::Tr(
			"Open a chat first to summarize messages.",
			"Сначала откройте чат для пересказа сообщений.",
			"Öffne zuerst einen Chat, um Nachrichten zusammenzufassen."));
#endif
		return;
	}
	auto unread = owner.unreadSnapshots(
		peerId,
		owner.activeTopicRootId(),
		kDigestLimit);
	if (unread.isEmpty()) {
#if defined(SPARK_DESKTOP_BUILD)
		showToast(Spark::Tr(
			"No messages loaded in this chat yet to summarize.",
			"В этом чате пока нет загруженных сообщений для пересказа.",
			"In diesem Chat sind noch keine Nachrichten zum Zusammenfassen geladen."));
#else
		owner.showToast(Spark::Tr(
			"No messages loaded in this chat yet to summarize.",
			"В этом чате пока нет загруженных сообщений для пересказа.",
			"In diesem Chat sind noch keine Nachrichten zum Zusammenfassen geladen."));
#endif
		return;
	}

#if defined(SPARK_DESKTOP_BUILD)
	EnrichSnapshotsWithSpeakerNames(ResolveSessionController(this), unread);
#endif

	const auto guard = QPointer<CommandPaletteBox>(this);
	const auto account = _accountId;

	QVector<SearchHit> citations;
	citations.reserve(unread.size());
	for (const auto &message : unread) {
		SearchHit hit;
		hit.accountId = account;
		hit.peerId = message.peerId;
		hit.msgId = message.msgId;
		hit.topicRootId = message.topicRootId;
		hit.textPlain = Spark::Tr(
			"Msg %1: %2",
			"Сообщ. %1: %2",
			"Nachr. %1: %2")
			.arg(message.msgId)
			.arg(message.textPlain.simplified().left(100));
		citations.push_back(std::move(hit));
	}
	applyHits(citations, {});

#if defined(SPARK_DESKTOP_BUILD)
	ShowSparkStreamingBox(
		ResolveSessionController(this),
		owner.mainWindow(),
		Spark::Tr("Chat Summary", "Сводка чата", "Chat-Zusammenfassung"),
		Spark::Tr(
			"Summarizing chat messages locally...",
			"Локальный пересказ сообщений чата...",
			"Chatnachrichten werden lokal zusammengefasst..."),
		[=](Ai::TextDone done, Ai::TokenDone token) {
			return Ai::Engine::instance().requestDigest(
				account,
				unread,
				kDigestLimit,
				std::move(done),
				std::move(token));
		});
#else
	_digestRequest = Ai::Engine::instance().requestDigest(
		account,
		unread,
		kDigestLimit,
		[guard, account](QString text, QString error) {
			if (!guard || !hasHost(account) || SparkSettings::streamerMode()) {
				return;
			}
			if (!error.isEmpty()) {
				host(account).showToast(error);
				return;
			}
			TextResult(
				host(account).mainWindow(),
				Spark::Tr(
					"Spark local digest",
					"Локальная сводка Spark",
					"Lokale Spark-Zusammenfassung"),
				text);
		});
#endif
}

#if defined(SPARK_DESKTOP_BUILD)
CommandPaletteBox::CommandPaletteBox(QWidget *parent, AccountId accountId)
: _accountId(accountId ? accountId : ResolveAccountForWidget(parent)) {
}

void CommandPaletteBox::Show(QWidget *parent) {
	Show(parent, ResolveAccountForWidget(parent));
}

void CommandPaletteBox::Show(QWidget *parent, AccountId accountId) {
	if (SparkSettings::streamerMode()) {
		return;
	}
	const auto resolved = accountId
		? accountId
		: ResolveAccountForWidget(parent);
	ShowBoxOnWidget(parent, Box<CommandPaletteBox>(resolved));
}

void CommandPaletteBox::prepare() {
	setTitle(Spark::TrValue(
		"Spark Command Palette",
		"Палитра команд Spark",
		"Spark-Befehlspalette"));
	setDimensions(st::boxWideWidth * 2, st::boxMaxListHeight);
	_d = std::make_unique<DesktopPrivate>();
	auto content = object_ptr<::Ui::VerticalLayout>(this);
	const auto layout = content.data();
	const auto input = layout->add(
		object_ptr<::Ui::InputField>(
			this,
			st::defaultInputField,
			Spark::TrValue(
				"Search messages, type = for math, or filter actions...",
				"Поиск сообщений, = для расчётов или фильтр команд...",
				"Nachrichten suchen, = für Mathe oder Aktionen filtern..."),
			QString()),
		st::boxRowPadding);
	::Ui::PostponeCall(this, [=] {
		input->setFocusFast();
	});

	{
		auto mathInner = object_ptr<::Ui::VerticalLayout>(layout);
		Settings::AddButtonWithLabel(
			mathInner.data(),
			_d->mathText.value(),
			Spark::TrValue("copy", "копировать", "kopieren"),
			st::defaultSettingsButton
		)->setClickedCallback([this] {
			if (!_d || _d->mathValue.isEmpty()) {
				return;
			}
			QGuiApplication::clipboard()->setText(_d->mathValue);
			showToast(Spark::Tr(
				"Copied \"%1\" to clipboard.",
				"Скопировано «%1» в буфер обмена.",
				"„%1“ in die Zwischenablage kopiert.").arg(_d->mathValue));
		});
		auto mathWrap = object_ptr<::Ui::SlideWrap<::Ui::VerticalLayout>>(
			layout,
			std::move(mathInner));
		_d->mathWrap = mathWrap.data();
		layout->add(std::move(mathWrap));
		_d->mathWrap->toggle(false, anim::type::instant);

		_d->updateMath = [this](const QString &rawQuery) {
			if (!_d || !_d->mathWrap) {
				return;
			}
			const auto mathRes = EvaluatePaletteMath(rawQuery);
			if (mathRes.ok) {
				_d->mathValue = mathRes.formatted;
				_d->mathText = Spark::Tr(
					"= %1 (Click to Copy)",
					"= %1 (Нажмите, чтобы скопировать)",
					"= %1 (Klicken zum Kopieren)").arg(mathRes.formatted);
				_d->mathWrap->toggle(true, anim::type::instant);
			} else {
				_d->mathValue.clear();
				_d->mathWrap->toggle(false, anim::type::instant);
			}
		};
	}

	Settings::AddButtonWithLabel(
		layout,
		Spark::TrValue(
			"Summarize Chat / Unread",
			"Пересказать чат / непрочитанное",
			"Chat / Ungelesene zusammenfassen"),
		Spark::TrValue("local AI", "локальный ИИ", "lokale KI"),
		st::defaultSettingsButton
	)->setClickedCallback([this] {
		digest();
	});

	Settings::AddButtonWithLabel(
		layout,
		Spark::TrValue(
			"Spark Settings",
			"Настройки Spark",
			"Spark-Einstellungen"),
		Spark::TrValue(
			"privacy, local AI, customization",
			"приватность, локальный ИИ, оформление",
			"Datenschutz, lokale KI, Anpassung"),
		st::defaultSettingsButton
	)->setClickedCallback([this] {
		const auto parentWindow = hasHost(_accountId)
			? host(_accountId).mainWindow()
			: nullptr;
		if (const auto controller = ResolveSessionController(
				parentWindow ? parentWindow : this)) {
			closeBox();
			controller->showSettings(SparkSettingsId());
		} else {
			SparkSettingsBox::Show(parentWindow, _accountId);
		}
	});

	Settings::AddButtonWithLabel(
		layout,
		Spark::TrValue(
			"Plugin Settings",
			"Настройки плагинов",
			"Plugin-Einstellungen"),
		Spark::TrValue("Python plugins", "плагины Python", "Python-Plugins"),
		st::defaultSettingsButton
	)->setClickedCallback([this] {
		ShowPluginManager(
			hasHost(_accountId) ? host(_accountId).mainWindow() : nullptr,
			_accountId);
	});

	for (const auto &entry : kGhosts) {
		const auto labelState = _d->lifetime.make_state<rpl::variable<QString>>(
			GhostLabel(entry));
		const auto button = Settings::AddButtonWithLabel(
			layout,
			labelState->value(),
			Spark::TrValue("toggle", "перекл.", "umschalten"),
			st::defaultSettingsButton);
		button->setClickedCallback([this, entry, labelState] {
			auto mask = SparkSettings::ghostSubModes();
			ghostSet(mask, entry.mode, !ghostHas(mask, entry.mode));
			SparkSettings::setGhostSubModes(mask);
			*labelState = GhostLabel(entry);
			_d->hint = Spark::Tr(
				"Ghost preference updated.",
				"Настройка призрака обновлена.",
				"Geistermodus-Einstellung aktualisiert.");
		});
	}

	::Ui::AddSubsectionTitle(layout, _d->hint.value());
	for (auto i = 0; i < DesktopPrivate::kMaxRows; ++i) {
		auto row = std::make_unique<DesktopPrivate::Row>();
		auto inner = object_ptr<::Ui::VerticalLayout>(layout);
		const auto rowButton = Settings::AddButtonWithLabel(
			inner.data(),
			row->text.value(),
			rpl::single(QString()),
			st::defaultSettingsButton);
		rowButton->setAllowTextLines(2);
		rowButton->setClickedCallback([this, i] {
			const auto &row = _d->rows[static_cast<std::size_t>(i)];
			if (row->action) {
				row->action();
			}
		});
		row->button = rowButton;
		auto wrap = object_ptr<::Ui::SlideWrap<::Ui::VerticalLayout>>(
			layout,
			std::move(inner));
		row->wrap = wrap.data();
		layout->add(std::move(wrap));
		row->wrap->toggle(false, anim::type::instant);
		_d->rows.push_back(std::move(row));
	}

	_d->updateSelection = [this] {
		if (!_d) {
			return;
		}
		for (auto i = 0; i < static_cast<int>(_d->rows.size()); ++i) {
			auto &row = _d->rows[static_cast<std::size_t>(i)];
			const bool active = (i == _d->selectedIndex && i < _d->visibleCount);
			if (row->button) {
				row->button->setSynteticOver(active);
			}
			if (active && row->wrap) {
				scrollToWidget(row->wrap);
			}
		}
	};
	_d->activateSelected = [this]() -> bool {
		if (!_d || _d->visibleCount <= 0) {
			return false;
		}
		const int idx = (_d->selectedIndex >= 0
			&& _d->selectedIndex < _d->visibleCount)
			? _d->selectedIndex
			: 0;
		const auto &row = _d->rows[static_cast<std::size_t>(idx)];
		if (row->action) {
			row->action();
			return true;
		}
		return false;
	};

	input->customUpDown(true);
	class PaletteKeyFilter final : public QObject {
	public:
		PaletteKeyFilter(
			QObject *parent,
			Fn<void(int)> moveSelection,
			Fn<bool()> activate)
		: QObject(parent)
		, _moveSelection(std::move(moveSelection))
		, _activate(std::move(activate)) {
		}

	protected:
		bool eventFilter(QObject *watched, QEvent *event) override {
			if (event->type() == QEvent::KeyPress) {
				const auto keyEvent = static_cast<QKeyEvent *>(event);
				const auto key = keyEvent->key();
				if (key == Qt::Key_Down) {
					if (_moveSelection) {
						_moveSelection(1);
					}
					return true;
				}
				if (key == Qt::Key_Up) {
					if (_moveSelection) {
						_moveSelection(-1);
					}
					return true;
				}
				if ((key == Qt::Key_Return || key == Qt::Key_Enter)
					&& (keyEvent->modifiers() & (Qt::ShiftModifier
						| Qt::ControlModifier | Qt::AltModifier)) == 0) {
					if (_activate && _activate()) {
						return true;
					}
				}
			}
			return QObject::eventFilter(watched, event);
		}

	private:
		Fn<void(int)> _moveSelection;
		Fn<bool()> _activate;
	};
	const auto keyFilter = new PaletteKeyFilter(
		this,
		[this](int delta) {
			if (!_d || _d->visibleCount <= 0) {
				return;
			}
			if (_d->selectedIndex < 0 || _d->selectedIndex >= _d->visibleCount) {
				_d->selectedIndex = (delta > 0) ? 0 : (_d->visibleCount - 1);
			} else {
				_d->selectedIndex = (_d->selectedIndex + delta + _d->visibleCount)
					% _d->visibleCount;
			}
			if (_d->updateSelection) {
				_d->updateSelection();
			}
		},
		_d->activateSelected);
	input->rawTextEdit()->installEventFilter(keyFilter);

	addButton(
		Spark::TrValue("Close", "Закрыть", "Schließen"),
		[this] {
			closeBox();
		});

	_debounce = new QTimer(this);
	_debounce->setSingleShot(true);
	_debounce->setInterval(kDebounceMs);
	QObject::connect(_debounce, &QTimer::timeout, this, [this, input] {
		search(input->getLastText());
	});
	_d->lifetime.add(input->changes().start([this, input] {
		Ai::Engine::cancel(_searchRequest);
		if (_d && _d->updateMath) {
			_d->updateMath(input->getLastText());
		}
		_debounce->start();
	}, [] {}, [] {}));
	applyHits({}, {});
	setInnerWidget(std::move(content));
}

void CommandPaletteBox::applyHits(
		const QVector<SearchHit> &hits,
		const QString &error) {
	if (!_d) {
		return;
	}
	struct RowEntry {
		QString text;
		std::function<void()> action;
	};
	std::vector<RowEntry> entries;
	entries.reserve(_d->rows.size());

	struct ScoredQuickAction {
		int score = 0;
		const PaletteQuickAction *entry = nullptr;
	};
	std::vector<ScoredQuickAction> matchedQuick;
	for (const auto &quick : kPaletteQuickActions) {
		const int score = ScoreQuickAction(quick, _query);
		if (score >= 0) {
			matchedQuick.push_back({ score, &quick });
		}
	}
	if (!_query.isEmpty()) {
		std::stable_sort(
			matchedQuick.begin(),
			matchedQuick.end(),
			[](const auto &a, const auto &b) { return a.score > b.score; });
	}

	for (const auto &matched : matchedQuick) {
		const auto &quick = *matched.entry;
		const auto kind = quick.kind;
		const auto title = Spark::Tr(quick.en, quick.ru, quick.de);
		const auto exprSeed = (_query.startsWith(QLatin1Char('='))
			? _query.mid(1).trimmed()
			: EvaluatePaletteMath(_query).ok
			? _query
			: QString());
		entries.push_back({
			.text = Spark::Tr("[Action] %1", "[Действие] %1", "[Aktion] %1")
				.arg(title),
			.action = [this, kind, exprSeed] {
				if (kind == PaletteQuickActionKind::AudioMiniPlayer) {
					closeBox();
					ToggleAudioMiniPlayer();
					return;
				}
				const auto parentWindow = hasHost(_accountId)
					? host(_accountId).mainWindow()
					: nullptr;
				const auto controller = ResolveWindowSessionController(
					this,
					_accountId);
				if (kind == PaletteQuickActionKind::ThemeStudio) {
					closeBox();
					ShowThemeStudioBox(controller, parentWindow);
					return;
				}
				if (kind == PaletteQuickActionKind::PluginMarketplace) {
					closeBox();
					ShowPluginManager(parentWindow, _accountId);
					return;
				}
				if (kind == PaletteQuickActionKind::AiModelHub) {
					closeBox();
					ShowAiModelHubBox(controller, parentWindow);
					return;
				}
				if (kind == PaletteQuickActionKind::DeveloperInspectorClipboard) {
					const auto clip = QGuiApplication::clipboard()->text();
					closeBox();
					ShowDeveloperInspectorBox(controller, clip);
					return;
				}
				if (!controller) {
					showToast(Spark::Tr(
						"Sign in to an account first.",
						"Сначала войдите в аккаунт.",
						"Melde dich zuerst bei einem Konto an."));
					return;
				}
				closeBox();
				switch (kind) {
				case PaletteQuickActionKind::UnifiedUnreadInbox:
					ShowUnifiedUnreadInboxBox(controller);
					break;
				case PaletteQuickActionKind::MorningBriefing:
					ShowMorningBriefingBox(controller);
					break;
				case PaletteQuickActionKind::VoiceCircleStudio:
					MediaStudio::ShowMediaCircleVoiceStudioBox(
						controller,
						nullptr);
					break;
				case PaletteQuickActionKind::SystemAudioRecorder:
					MediaStudio::ShowSystemAudioRecorderBox(
						controller,
						nullptr);
					break;
				case PaletteQuickActionKind::SnoozedChats:
					ShowSnoozedChatsBox(controller);
					break;
				case PaletteQuickActionKind::SnippetsManager:
					ShowSnippetsManagerBox(controller);
					break;
				case PaletteQuickActionKind::Bookmarks:
					ShowLocalBookmarksBox(controller);
					break;
				case PaletteQuickActionKind::SpamAndShadowban:
					ShowSpamAndShadowbanBox(controller);
					break;
				case PaletteQuickActionKind::MathEvaluator:
					ShowMathEvaluatorBox(controller, exprSeed);
					break;
				case PaletteQuickActionKind::DeviceModel:
					ShowDeviceModelBox(controller);
					break;
				case PaletteQuickActionKind::BackupRestore:
					ShowBackupRestoreBox(controller);
					break;
				case PaletteQuickActionKind::RadarFeed:
					ShowRadarFeedBox(controller);
					break;
				case PaletteQuickActionKind::AudioMiniPlayer:
					ToggleAudioMiniPlayer();
					break;
				case PaletteQuickActionKind::AppearanceMaterial:
					ShowAppearanceMaterialAndMonoBox(controller);
					break;
				case PaletteQuickActionKind::TileTwoPanes:
					TileSparkWindows(controller, 2);
					break;
				case PaletteQuickActionKind::TileThreePanes:
					TileSparkWindows(controller, 3);
					break;
				case PaletteQuickActionKind::ThemeStudio:
				case PaletteQuickActionKind::PluginMarketplace:
				case PaletteQuickActionKind::AiModelHub:
				case PaletteQuickActionKind::DeveloperInspectorClipboard:
					break;
				}
			},
		});
	}
	const auto quickCount = static_cast<int>(entries.size());

	const auto sessionController = ResolveWindowSessionController(
		this,
		_accountId);
	auto chatCount = 0;
	if (sessionController
		&& !_query.isEmpty()
		&& !_query.startsWith(QLatin1Char('='))
		&& !_query.startsWith(QLatin1Char('/'))) {
		struct MatchedChat {
			int score = 0;
			::PeerId peerId;
			QString label;
		};
		std::vector<MatchedChat> chats;
		const auto list = sessionController->session().data().chatsList()->indexed();
		for (const auto &row : list->all()) {
			const auto history = row->history();
			if (!history || !history->peer) {
				continue;
			}
			const auto peer = history->peer;
			int score = BestQueryMatchScore(peer->name(), _query);
			const auto uname = peer->username();
			if (!uname.isEmpty()) {
				score = std::max(score, BestQueryMatchScore(u"@"_q + uname, _query));
			}
			if (score >= 0) {
				const auto title = uname.isEmpty()
					? peer->name()
					: u"%1 (@%2)"_q.arg(peer->name(), uname);
				chats.push_back({
					score,
					peer->id,
					Spark::Tr("[Chat] %1", "[Чат] %1", "[Chat] %1").arg(title),
				});
			}
		}
		std::stable_sort(
			chats.begin(),
			chats.end(),
			[](const auto &a, const auto &b) { return a.score > b.score; });
		constexpr int kMaxChatResults = 6;
		for (const auto &chat : chats) {
			if (chatCount >= kMaxChatResults
				|| entries.size() >= _d->rows.size()) {
				break;
			}
			++chatCount;
			const auto targetPeerId = chat.peerId;
			entries.push_back({
				.text = chat.label,
				.action = [this, targetPeerId] {
					if (const auto sc = ResolveWindowSessionController(
							this,
							_accountId)) {
						if (const auto peer = sc->session().data().peerLoaded(
								targetPeerId)) {
							closeBox();
							sc->showPeerHistory(peer, ::Window::SectionShow());
						}
					}
				},
			});
		}
	}

	auto hitCount = 0;
	for (const auto &hit : hits) {
		if (hit.accountId != _accountId) {
			continue;
		}
		if (entries.size() >= _d->rows.size()) {
			break;
		}
		++hitCount;
		QString chatTitle;
		QString senderName;
		QString dateText;
		if (sessionController) {
			const auto tdPeerId = ::PeerId(static_cast<uint64>(hit.peerId));
			if (const auto peer = sessionController->session().data().peerLoaded(
					tdPeerId)) {
				chatTitle = peer->name();
			}
			if (const auto item = sessionController->session().data().message(
					tdPeerId,
					::MsgId(static_cast<int64>(hit.msgId)))) {
				senderName = item->from()->name();
				if (item->date() > 0) {
					dateText = base::unixtime::parse(item->date()).toString(
						u"dd.MM HH:mm"_q);
				}
			}
		}
		if ((senderName.isEmpty() || dateText.isEmpty())
			&& hasHost(hit.accountId)) {
			if (const auto snap = host(hit.accountId).liveSnapshot(
					hit.peerId,
					hit.msgId)) {
				if (dateText.isEmpty() && snap->date > 0) {
					dateText = base::unixtime::parse(snap->date).toString(
						u"dd.MM HH:mm"_q);
				}
				if (senderName.isEmpty() && snap->senderId != 0 && sessionController) {
					if (const auto sp = sessionController->session().data().peerLoaded(
							::PeerId(static_cast<uint64>(snap->senderId)))) {
						senderName = sp->name();
					}
				}
			}
		}
		if (chatTitle.isEmpty()) {
			chatTitle = Spark::Tr("Chat %1", "Чат %1", "Chat %1")
				.arg(hit.peerId);
		}
		QStringList headerParts;
		headerParts.push_back(u"[%1] %2"_q.arg(
			hit.source == SearchSource::Semantic
				? Spark::Tr("AI", "ИИ", "KI")
				: Spark::Tr("text", "текст", "Text"),
			chatTitle));
		if (!senderName.isEmpty()) {
			headerParts.push_back(senderName);
		}
		if (!dateText.isEmpty()) {
			headerParts.push_back(dateText);
		}
		const auto snippet = hit.textPlain.simplified().left(110);
		entries.push_back({
			.text = u"%1\n%2"_q.arg(
				headerParts.join(u" · "_q),
				snippet),
			.action = [this, hit] {
				if (hasHost(hit.accountId)) {
					closeBox();
					host(hit.accountId).openMessage(hit.peerId, hit.msgId);
				}
			},
		});
	}

	if (_query.isEmpty()) {
		_d->hint = Spark::Tr(
			"Quick actions (type to search chats/messages or = for math)",
			"Быстрые действия (поиск чатов/сообщений или = для расчётов)",
			"Schnellaktionen (Chats/Nachrichten suchen oder = für Mathe)");
	} else if (_query.startsWith(QLatin1Char('='))) {
		const auto expr = _query.mid(1).trimmed();
		if (expr.isEmpty()) {
			_d->hint = Spark::Tr(
				"Type a math expression after =",
				"Введите математическое выражение после =",
				"Gib einen mathematischen Ausdruck nach = ein");
		} else {
			const auto mathRes = PowerTools::evaluateMathExpression(expr);
			_d->hint = mathRes.ok
				? Spark::Tr(
					"Math evaluation",
					"Вычисление выражения",
					"Mathematische Auswertung")
				: (mathRes.error.isEmpty()
					? Spark::Tr(
						"Invalid math expression",
						"Некорректное выражение",
						"Ungültiger mathematischer Ausdruck")
					: mathRes.error);
		}
	} else if (!error.isEmpty() && quickCount == 0 && chatCount == 0) {
		_d->hint = error;
	} else {
		_d->hint = Spark::Tr(
			"%1 local result(s).",
			"Локальных результатов: %1.",
			"%1 lokale(s) Ergebnis(se).").arg(quickCount + chatCount + hitCount);
	}

	_d->visibleCount = static_cast<int>(
		(std::min)(entries.size(), _d->rows.size()));
	_d->selectedIndex = (_d->visibleCount > 0) ? 0 : -1;

	for (auto i = 0; i < static_cast<int>(_d->rows.size()); ++i) {
		auto &row = _d->rows[static_cast<std::size_t>(i)];
		if (i < static_cast<int>(entries.size())) {
			row->text = std::move(entries[static_cast<std::size_t>(i)].text);
			row->action = std::move(entries[static_cast<std::size_t>(i)].action);
			row->wrap->toggle(true, anim::type::instant);
		} else {
			row->action = {};
			row->wrap->toggle(false, anim::type::instant);
		}
	}
	if (_d->updateSelection) {
		_d->updateSelection();
	}
}
#else
CommandPaletteBox::CommandPaletteBox(QWidget *parent, AccountId accountId)
: QDialog(parent)
, _accountId(accountId ? accountId : host().activeAccountId()) {
	setWindowTitle(Spark::Tr(
		"Spark Command Palette",
		"Палитра команд Spark",
		"Spark-Befehlspalette"));
	const auto layout = new QVBoxLayout(this);
	_input = new QLineEdit(this);
	_input->setPlaceholderText(Spark::Tr(
		"Search captured messages of this account",
		"Поиск сохранённых сообщений этого аккаунта",
		"Gespeicherte Nachrichten dieses Kontos durchsuchen"));
	_results = new QListWidget(this);
	_hint = new QLabel(this);
	layout->addWidget(_input);
	layout->addWidget(_results);
	layout->addWidget(_hint);
	const auto summary = new QPushButton(
		Spark::Tr(
			"Summarize Chat / Unread",
			"Пересказать чат / непрочитанное",
			"Chat / Ungelesene zusammenfassen"),
		this);
	layout->addWidget(summary);
	connect(summary, &QPushButton::clicked, this, [this] { digest(); });
	_debounce = new QTimer(this);
	_debounce->setSingleShot(true);
	_debounce->setInterval(kDebounceMs);
	connect(_input, &QLineEdit::textChanged, this, [this] {
		Ai::Engine::cancel(_searchRequest);
		_debounce->start();
	});
	connect(_debounce, &QTimer::timeout, this, [this] {
		search(_input->text());
	});
	connect(
		_results,
		&QListWidget::itemActivated,
		this,
		[this](QListWidgetItem *) {
			const auto i = _results->currentRow();
			if (i >= 0 && i < _hits.size()) {
				const auto &hit = _hits[i];
				host(hit.accountId).openMessage(hit.peerId, hit.msgId);
			}
		});
}

void CommandPaletteBox::Show(QWidget *parent) {
	Show(parent, host().activeAccountId());
}

void CommandPaletteBox::Show(QWidget *parent, AccountId accountId) {
	if (SparkSettings::streamerMode()) {
		return;
	}
	const auto box = new CommandPaletteBox(parent, accountId);
	box->setAttribute(Qt::WA_DeleteOnClose);
	box->setProperty("sparkSensitiveOverlay", true);
	box->show();
}

void CommandPaletteBox::applyHits(
		const QVector<SearchHit> &hits,
		const QString &error) {
	_hits = hits;
	_results->clear();
	for (const auto &hit : hits) {
		if (hit.accountId == _accountId) {
			_results->addItem(hit.textPlain.simplified().left(160));
		}
	}
	_hint->setText(error.isEmpty()
		? Spark::Tr(
			"%1 local results",
			"Локальных результатов: %1",
			"%1 lokale Ergebnisse").arg(hits.size())
		: error);
}
#endif

void ShowLocalTranscription(
		QWidget *parent,
		AccountId accountId,
		const QString &mediaPath) {
	if (!accountId || mediaPath.isEmpty() || SparkSettings::streamerMode()) {
		return;
	}
#if defined(SPARK_DESKTOP_BUILD)
	ShowSparkStreamingBox(
		ResolveSessionController(parent),
		parent,
		Spark::Tr(
			"Voice Transcription",
			"Расшифровка голоса",
			"Sprachtranskription"),
		Spark::Tr(
			"Transcribing locally with Whisper...",
			"Локальная расшифровка через Whisper...",
			"Lokale Transkription mit Whisper..."),
		[=](Ai::TextDone done, Ai::TokenDone) {
			return Ai::Engine::instance().requestTranscription(
				accountId,
				mediaPath,
				std::move(done));
		});
#else
	if (!parent) {
		return;
	}
	const auto box = new QDialog(parent);
	box->setAttribute(Qt::WA_DeleteOnClose);
	box->setProperty("sparkSensitiveOverlay", true);
	box->setWindowTitle(Spark::Tr(
		"Spark local Whisper transcription",
		"Локальная расшифровка Spark (Whisper)",
		"Lokale Spark-Whisper-Transkription"));
	const auto layout = new QVBoxLayout(box);
	const auto output = new QTextBrowser(box);
	output->setPlainText(Spark::Tr(
		"Transcribing locally…",
		"Локальная расшифровка…",
		"Lokale Transkription läuft…"));
	output->setOpenExternalLinks(false);
	layout->addWidget(output);
	const auto cancel = new QPushButton(
		Spark::Tr("Cancel / Close", "Отмена / Закрыть", "Abbrechen / Schließen"),
		box);
	layout->addWidget(cancel);
	QObject::connect(cancel, &QPushButton::clicked, box, &QDialog::close);
	const auto guard = QPointer<QDialog>(box);
	const auto request = Ai::Engine::instance().requestTranscription(
		accountId,
		mediaPath,
		[guard, output, accountId](QString text, QString error) {
			if (guard && hasHost(accountId) && !SparkSettings::streamerMode()) {
				output->setPlainText(error.isEmpty() ? text : error);
			}
		});
	QObject::connect(box, &QObject::destroyed, [request] {
		Ai::Engine::cancel(request);
	});
	box->show();
#endif
}

#if defined(SPARK_DESKTOP_BUILD)

void ShowSparkComposerAiMenu(
		not_null<Window::SessionController*> controller,
		QWidget *anchor,
		Fn<QString()> readDraft,
		Fn<void(QString)> applyDraft,
		PeerId peerId,
		TopicRootId topicRootId) {
	if (SparkSettings::streamerMode()) {
		return;
	}
	const auto accountId = static_cast<AccountId>(
		controller->session().userId().bare);
	const auto controllerWeak = base::make_weak(controller.get());
	const auto draft = readDraft ? readDraft() : QString();
	const auto hasDraft = !draft.trimmed().isEmpty();

	const auto menuParent = anchor
		? anchor->window()
		: static_cast<QWidget*>(controller->widget().get());
	const auto menu = new ::Ui::PopupMenu(menuParent, st::popupMenuWithIcons);
	menu->deleteOnHide(true);

	const auto applyWithToast = [=](QString updated) {
		if (applyDraft) {
			applyDraft(std::move(updated));
		}
		if (const auto strong = controllerWeak.get()) {
			strong->showToast(Spark::Tr(
				"Draft updated.",
				"Черновик обновлён.",
				"Entwurf aktualisiert."));
		}
	};

	if (hasDraft) {
		menu->addAction(
			Spark::Tr(
				"Fix Grammar && Clarity",
				"Исправить грамматику и стиль",
				"Grammatik && Klarheit verbessern"),
			[=] {
				const auto strong = controllerWeak.get();
				if (!strong) {
					return;
				}
				const auto latest = readDraft ? readDraft() : draft;
				if (latest.trimmed().isEmpty()) {
					return;
				}
				const auto convContext = BuildConversationContext(
					strong,
					peerId,
					topicRootId);
				ShowSparkStreamingBox(
					strong,
					menuParent,
					Spark::Tr(
						"Fix Grammar & Clarity",
						"Исправить грамматику и стиль",
						"Grammatik & Klarheit verbessern"),
					Spark::Tr(
						"Polishing draft locally...",
						"Локальное улучшение текста...",
						"Entwurf wird lokal überarbeitet..."),
					[=](Ai::TextDone done, Ai::TokenDone token) {
						return StartContextAwareRewrite(
							accountId,
							latest,
							u"clear, natural, and grammatically correct"_q,
							convContext,
							std::move(done),
							std::move(token));
					},
					Spark::Tr("Replace Draft", "Заменить черновик", "Entwurf ersetzen"),
					applyWithToast);
			},
			&st::menuIconEdit);

		auto toneMenu = std::make_unique<::Ui::PopupMenu>(
			menu,
			st::popupMenuWithIcons);
		struct ToneOption {
			const char *en;
			const char *ru;
			const char *de;
			const char *promptTone;
		};
		constexpr ToneOption kTones[] = {
			{ "Friendly", "Дружелюбный", "Freundlich", "warm and friendly" },
			{ "Professional", "Профессиональный", "Professionell", "clear and professional" },
			{ "Concise", "Краткий", "Prägnant", "short and concise" },
			{ "Formal", "Официальный", "Formell", "polite and formal" },
		};
		for (const auto &tone : kTones) {
			const auto toneLabel = Spark::Tr(tone.en, tone.ru, tone.de);
			const auto toneInstruction = QString::fromUtf8(tone.promptTone);
			toneMenu->addAction(toneLabel, [=] {
				const auto strong = controllerWeak.get();
				if (!strong) {
					return;
				}
				const auto latest = readDraft ? readDraft() : draft;
				if (latest.trimmed().isEmpty()) {
					return;
				}
				const auto convContext = BuildConversationContext(
					strong,
					peerId,
					topicRootId);
				ShowSparkStreamingBox(
					strong,
					menuParent,
					Spark::Tr(
						"Change Tone: %1",
						"Смена тона: %1",
						"Tonfall ändern: %1").arg(toneLabel),
					Spark::Tr(
						"Rewriting draft in %1 tone...",
						"Переписывание черновика (тон: %1)...",
						"Entwurf wird im Ton „%1“ umformuliert...")
						.arg(toneLabel.toLower()),
					[=](Ai::TextDone done, Ai::TokenDone token) {
						return StartContextAwareRewrite(
							accountId,
							latest,
							toneInstruction,
							convContext,
							std::move(done),
							std::move(token));
					},
					Spark::Tr("Replace Draft", "Заменить черновик", "Entwurf ersetzen"),
					applyWithToast);
			});
		}
		menu->addAction(
			Spark::Tr("Change Tone", "Изменить тон", "Tonfall ändern"),
			std::move(toneMenu),
			&st::menuIconCustomize);

		const auto defaultLang = EffectiveTargetLanguage();
		const auto defaultLangDisplay = DisplayAiLanguageName(defaultLang);
		menu->addAction(
			Spark::Tr(
				"Translate Draft to %1",
				"Перевести черновик (%1)",
				"Entwurf übersetzen (%1)").arg(defaultLangDisplay),
			[=] {
				const auto strong = controllerWeak.get();
				if (!strong) {
					return;
				}
				const auto latest = readDraft ? readDraft() : draft;
				if (latest.trimmed().isEmpty()) {
					return;
				}
				ShowSparkStreamingBox(
					strong,
					menuParent,
					Spark::Tr(
						"Translate Draft to %1",
						"Перевести черновик (%1)",
						"Entwurf übersetzen (%1)").arg(defaultLangDisplay),
					Spark::Tr(
						"Translating draft to %1...",
						"Перевод черновика (%1)...",
						"Entwurf wird übersetzt (%1)...").arg(defaultLangDisplay),
					[=](Ai::TextDone done, Ai::TokenDone token) {
						return Ai::Engine::instance().requestTranslation(
							accountId,
							latest,
							defaultLang,
							std::move(done),
							std::move(token));
					},
					Spark::Tr("Replace Draft", "Заменить черновик", "Entwurf ersetzen"),
					applyWithToast);
			},
			&st::menuIconTranslate);

		auto translateMenu = std::make_unique<::Ui::PopupMenu>(
			menu,
			st::popupMenuWithIcons);
		for (const auto *langRaw : kAiLanguages) {
			const auto lang = QString::fromUtf8(langRaw);
			const auto displayLang = DisplayAiLanguageName(lang);
			translateMenu->addAction(displayLang, [=] {
				const auto strong = controllerWeak.get();
				if (!strong) {
					return;
				}
				const auto latest = readDraft ? readDraft() : draft;
				if (latest.trimmed().isEmpty()) {
					return;
				}
				ShowSparkStreamingBox(
					strong,
					menuParent,
					Spark::Tr(
						"Translate Draft to %1",
						"Перевести черновик (%1)",
						"Entwurf übersetzen (%1)").arg(displayLang),
					Spark::Tr(
						"Translating draft to %1...",
						"Перевод черновика (%1)...",
						"Entwurf wird übersetzt (%1)...").arg(displayLang),
					[=](Ai::TextDone done, Ai::TokenDone token) {
						return Ai::Engine::instance().requestTranslation(
							accountId,
							latest,
							lang,
							std::move(done),
							std::move(token));
					},
					Spark::Tr("Replace Draft", "Заменить черновик", "Entwurf ersetzen"),
					applyWithToast);
			});
		}
		menu->addAction(
			Spark::Tr(
				"Translate Draft...",
				"Перевести черновик...",
				"Entwurf übersetzen..."),
			std::move(translateMenu),
			&st::menuIconTranslate);

		menu->addSeparator();
	}

	menu->addAction(
		Spark::Tr(
			"Summarize Chat / Unread",
			"Пересказать чат / непрочитанное",
			"Chat / Ungelesene zusammenfassen"),
		[=] {
			const auto strong = controllerWeak.get();
			if (!strong || !hasHost(accountId)) {
				return;
			}
			const auto effectivePeer = peerId
				? peerId
				: host(accountId).activePeerId();
			const auto effectiveTopic = peerId
				? topicRootId
				: host(accountId).activeTopicRootId();
			if (!effectivePeer) {
				strong->showToast(Spark::Tr(
					"Open a chat first to summarize.",
					"Сначала откройте чат для пересказа.",
					"Öffne zuerst einen Chat zum Zusammenfassen."));
				return;
			}
			auto snapshots = host(accountId).unreadSnapshots(
				effectivePeer,
				effectiveTopic,
				kDigestLimit);
			if (snapshots.isEmpty()) {
				strong->showToast(Spark::Tr(
					"No messages in this chat to summarize yet.",
					"В этом чате пока нет сообщений для пересказа.",
					"In diesem Chat gibt es noch keine Nachrichten zum Zusammenfassen."));
				return;
			}
			EnrichSnapshotsWithSpeakerNames(strong, snapshots);
			ShowSparkStreamingBox(
				strong,
				menuParent,
				Spark::Tr("Chat Summary", "Сводка чата", "Chat-Zusammenfassung"),
				Spark::Tr(
					"Summarizing chat messages locally...",
					"Локальный пересказ сообщений чата...",
					"Chatnachrichten werden lokal zusammengefasst..."),
				[=](Ai::TextDone done, Ai::TokenDone token) {
					return Ai::Engine::instance().requestDigest(
						accountId,
						snapshots,
						kDigestLimit,
						std::move(done),
						std::move(token));
				});
		},
		&st::menuIconArticle);

	menu->addAction(
		Spark::Tr("Ask Spark AI...", "Спросить Spark AI...", "Spark AI fragen..."),
		[=] {
			if (const auto strong = controllerWeak.get()) {
				ShowAskSparkAiBox(
					strong,
					readDraft,
					applyDraft,
					peerId,
					topicRootId);
			}
		},
		&st::menuIconBot);

	menu->addSeparator();

	menu->addAction(
		Spark::Tr(
			"Spark AI Settings...",
			"Настройки Spark AI...",
			"Spark-AI-Einstellungen..."),
		[=] {
			if (const auto strong = controllerWeak.get()) {
				strong->showSettings(SparkSettingsId());
			}
		},
		&st::menuIconSettings);

	auto popupPos = QCursor::pos();
	if (anchor) {
		menu->setForcedVerticalOrigin(::Ui::PopupMenu::VerticalOrigin::Bottom);
		popupPos = anchor->mapToGlobal(QPoint(anchor->width() / 2, 0));
	}
	menu->popup(::Ui::PopupMenu::ConstrainToParentScreen(menu, popupPos));
}

void ShowSparkItemTranscription(
		not_null<Window::SessionController*> controller,
		FullMsgId itemId) {
	if (SparkSettings::streamerMode()) {
		return;
	}
	const auto item = controller->session().data().message(itemId);
	const auto mediaWrapper = item ? item->media() : nullptr;
	const auto document = mediaWrapper ? mediaWrapper->document() : nullptr;
	if (!item || !document) {
		controller->showToast(Spark::Tr(
			"Voice or video message is unavailable.",
			"Голосовое или видеосообщение недоступно.",
			"Sprach- oder Videonachricht nicht verfügbar."));
		return;
	}

	const auto accountId = static_cast<AccountId>(
		controller->session().userId().bare);
	const auto sessionWeak = base::make_weak(&controller->session());
	const auto isRoundVideo = document->isVideoMessage();
	const auto extHint = DocumentExtensionHint(document);

	controller->show(Box([=](not_null<::Ui::GenericBox*> box) {
		struct TranscriptionState {
			std::shared_ptr<Data::DocumentMedia> mediaView;
			Ai::RequestHandle request;
			rpl::lifetime downloadLifetime;
			QString transcript;
			bool started = false;
			~TranscriptionState() {
				Ai::Engine::cancel(request);
			}
		};
		const auto state = box->lifetime().make_state<TranscriptionState>();

		box->setTitle(isRoundVideo
			? Spark::TrValue(
				"Video Message Transcription",
				"Расшифровка видеосообщения",
				"Videonachricht-Transkription")
			: Spark::TrValue(
				"Voice Transcription",
				"Расшифровка голоса",
				"Sprachtranskription"));
		box->setWidth(st::boxWideWidth);
		box->showLoading(true);

		const auto output = box->addRow(
			object_ptr<::Ui::FlatLabel>(
				box,
				isRoundVideo
					? Spark::Tr(
						"Preparing video message...",
						"Подготовка видеосообщения...",
						"Videonachricht wird vorbereitet...")
					: Spark::Tr(
						"Preparing voice message...",
						"Подготовка голосового сообщения...",
						"Sprachnachricht wird vorbereitet..."),
				st::boxLabel));
		output->setSelectable(true);
		output->setDoubleClickSelectsParagraph(true);

		box->addLeftButton(
			Spark::TrValue("Copy", "Копировать", "Kopieren"),
			[=] {
				if (state->transcript.trimmed().isEmpty()) {
					box->showToast(Spark::Tr(
						"Transcript is not ready yet.",
						"Расшифровка ещё не готова.",
						"Transkript ist noch nicht fertig."));
					return;
				}
				QGuiApplication::clipboard()->setText(state->transcript);
				box->showToast(Spark::Tr(
					"Transcript copied to clipboard.",
					"Расшифровка скопирована в буфер обмена.",
					"Transkript in die Zwischenablage kopiert."));
			});

		box->addButton(
			Spark::TrValue("Close", "Закрыть", "Schließen"),
			[=] {
				box->closeBox();
			});

		const auto handleDone = [=](QString text, QString error) {
			crl::on_main(box, [=] {
				box->showLoading(false);
				if (!error.isEmpty()) {
					output->setText(error);
					return;
				}
				state->transcript = text.trimmed();
				output->setText(state->transcript.isEmpty()
					? Spark::Tr(
						"(No speech detected.)",
						"(Речь не распознана.)",
						"(Keine Sprache erkannt.)")
					: state->transcript);
			});
		};

		const auto startFromPath = [=](const QString &path) {
			if (state->started) {
				return;
			}
			state->started = true;
			state->downloadLifetime.destroy();
			output->setText(Spark::Tr(
				"Transcribing locally with Whisper...",
				"Локальная расшифровка через Whisper...",
				"Lokale Transkription mit Whisper..."));
			state->request = Ai::Engine::instance().requestTranscription(
				accountId,
				path,
				handleDone);
		};

		const auto startFromBytes = [=](QByteArray bytes) {
			if (state->started) {
				return;
			}
			state->started = true;
			state->downloadLifetime.destroy();
			output->setText(Spark::Tr(
				"Transcribing locally with Whisper...",
				"Локальная расшифровка через Whisper...",
				"Lokale Transkription mit Whisper..."));
			state->request = Ai::Engine::instance().requestTranscriptionBytes(
				accountId,
				std::move(bytes),
				extHint,
				handleDone);
		};

		const auto diskPath = document->filepath(true);
		if (!diskPath.isEmpty() && QFileInfo::exists(diskPath)) {
			startFromPath(diskPath);
			return;
		}

		state->mediaView = document->createMediaView();
		state->mediaView->automaticLoad(itemId, item);
		if (!state->mediaView->bytes().isEmpty()) {
			startFromBytes(state->mediaView->bytes());
			return;
		}

		if (!document->loading()) {
			document->save(itemId, QString(), LoadFromCloudOrLocal, false);
		}
		if (!state->mediaView->bytes().isEmpty()) {
			startFromBytes(state->mediaView->bytes());
			return;
		}
		const auto postSavePath = document->filepath(true);
		if (!postSavePath.isEmpty() && QFileInfo::exists(postSavePath)) {
			startFromPath(postSavePath);
			return;
		}

		output->setText(isRoundVideo
			? Spark::Tr(
				"Downloading video message...",
				"Загрузка видеосообщения...",
				"Videonachricht wird heruntergeladen...")
			: Spark::Tr(
				"Downloading voice message...",
				"Загрузка голосового сообщения...",
				"Sprachnachricht wird heruntergeladen..."));

		if (const auto session = sessionWeak.get()) {
			session->downloaderTaskFinished(
			) | rpl::on_next([=] {
				if (state->started || !sessionWeak) {
					return;
				}
				if (state->mediaView && !state->mediaView->bytes().isEmpty()) {
					startFromBytes(state->mediaView->bytes());
					return;
				}
				const auto readyPath = document->filepath(true);
				if (!readyPath.isEmpty() && QFileInfo::exists(readyPath)) {
					startFromPath(readyPath);
				}
			}, state->downloadLifetime);
		}
	}), ::Ui::LayerOption::KeepOther);
}

void ShowSparkMessageAiAction(
		not_null<Window::SessionController*> controller,
		const QString &text,
		const QString &actionKind,
		const QString &targetLanguage) {
	const auto trimmed = text.trimmed();
	if (SparkSettings::streamerMode() || trimmed.isEmpty()) {
		return;
	}
	const auto accountId = static_cast<AccountId>(
		controller->session().userId().bare);
	const auto kind = actionKind.trimmed().toLower();

	if (kind == u"translate"_q) {
		const auto lang = !targetLanguage.trimmed().isEmpty()
			? targetLanguage.trimmed()
			: EffectiveTargetLanguage();
		const auto displayLang = DisplayAiLanguageName(lang);
		ShowSparkStreamingBox(
			controller,
			controller->widget().get(),
			Spark::Tr(
				"Translate to %1",
				"Перевод (%1)",
				"Übersetzung (%1)").arg(displayLang),
			Spark::Tr(
				"Translating locally to %1...",
				"Локальный перевод (%1)...",
				"Lokale Übersetzung (%1)...").arg(displayLang),
			[=](Ai::TextDone done, Ai::TokenDone token) {
				return Ai::Engine::instance().requestTranslation(
					accountId,
					trimmed,
					lang,
					std::move(done),
					std::move(token));
			});
	} else if (kind == u"summarize"_q) {
		ShowSparkStreamingBox(
			controller,
			controller->widget().get(),
			Spark::Tr(
				"Message Summary",
				"Краткое содержание",
				"Nachrichtenzusammenfassung"),
			Spark::Tr(
				"Summarizing message locally...",
				"Локальное составление сводки...",
				"Nachricht wird lokal zusammengefasst..."),
			[=](Ai::TextDone done, Ai::TokenDone token) {
				return Ai::Engine::instance().requestPrompt(
					accountId,
					u"Summarize the following message concisely into its key points. Keep the same language as the message unless requested otherwise. Output ONLY the summary."_q,
					trimmed,
					std::move(done),
					std::move(token));
			});
	} else if (kind == u"explain"_q) {
		ShowSparkStreamingBox(
			controller,
			controller->widget().get(),
			Spark::Tr(
				"Explain Message",
				"Объяснение сообщения",
				"Nachricht erklären"),
			Spark::Tr(
				"Analyzing message locally...",
				"Локальный анализ сообщения...",
				"Nachricht wird lokal analysiert..."),
			[=](Ai::TextDone done, Ai::TokenDone token) {
				return Ai::Engine::instance().requestPrompt(
					accountId,
					u"Explain the meaning, context, and any technical, cultural, or idiomatic references in the following message clearly and concisely."_q,
					trimmed,
					std::move(done),
					std::move(token));
			});
	}
}

void ShowSparkMessageMetadataBox(
		not_null<Window::SessionController*> controller,
		FullMsgId itemId) {
	if (SparkSettings::streamerMode()) {
		return;
	}
	const auto item = controller->session().data().message(itemId);
	if (!item) {
		controller->showToast(Spark::Tr(
			"Message is unavailable.",
			"Сообщение недоступно.",
			"Nachricht nicht verfügbar."));
		return;
	}

	struct MetadataRow {
		QString label;
		QString displayValue;
		QString copyValue;
	};
	std::vector<MetadataRow> rows;
	QJsonObject json;

	const auto pushRow = [&](
			const QString &label,
			const QString &displayValue,
			const QString &copyValue = {}) {
		if (displayValue.isEmpty()) {
			return;
		}
		rows.push_back({
			.label = label,
			.displayValue = displayValue,
			.copyValue = copyValue.isEmpty() ? displayValue : copyValue,
		});
	};

	const auto msgBare = item->id.bare;
	json.insert(u"message_id"_q, static_cast<qint64>(msgBare));
	json.insert(u"is_server_id"_q, IsServerMsgId(item->id));
	pushRow(
		Spark::Tr("Message ID", "ID сообщения", "Nachrichten-ID"),
		IsServerMsgId(item->id)
			? QString::number(msgBare)
			: Spark::Tr("%1 (local)", "%1 (локальное)", "%1 (lokal)")
				.arg(msgBare),
		QString::number(msgBare));

	const auto peer = item->history()->peer;
	auto barePeerId = uint64(0);
	auto botApiPeerId = QString();
	auto peerKindJson = QString();
	auto peerKindDisplay = QString();
	if (peerIsUser(peer->id)) {
		barePeerId = peerToUser(peer->id).bare;
		botApiPeerId = QString::number(barePeerId);
		if (peer->isSelf()) {
			peerKindJson = u"Saved Messages"_q;
			peerKindDisplay = Spark::Tr(
				"Saved Messages",
				"Избранное",
				"Gespeichertes");
		} else if (peer->asUser() && peer->asUser()->isBot()) {
			peerKindJson = u"Bot"_q;
			peerKindDisplay = Spark::Tr("Bot", "Бот", "Bot");
		} else {
			peerKindJson = u"User"_q;
			peerKindDisplay = Spark::Tr("User", "Пользователь", "Nutzer");
		}
	} else if (peerIsChat(peer->id)) {
		barePeerId = peerToChat(peer->id).bare;
		botApiPeerId = u"-%1"_q.arg(barePeerId);
		peerKindJson = u"Basic Group"_q;
		peerKindDisplay = Spark::Tr(
			"Basic Group",
			"Обычная группа",
			"Basisgruppe");
	} else if (peerIsChannel(peer->id)) {
		barePeerId = peerToChannel(peer->id).bare;
		botApiPeerId = u"-100%1"_q.arg(barePeerId);
		if (peer->isMegagroup()) {
			peerKindJson = u"Supergroup"_q;
			peerKindDisplay = Spark::Tr(
				"Supergroup",
				"Супергруппа",
				"Supergruppe");
		} else {
			peerKindJson = u"Channel"_q;
			peerKindDisplay = Spark::Tr("Channel", "Канал", "Kanal");
		}
	}
	json.insert(u"peer_id_bare"_q, QString::number(barePeerId));
	json.insert(u"peer_id_bot_api"_q, botApiPeerId);
	json.insert(u"peer_type"_q, peerKindJson);
	pushRow(
		Spark::Tr("Peer ID", "ID чата / профиля", "Peer-ID"),
		u"%1 · Bot API: %2 (%3)"_q
			.arg(barePeerId)
			.arg(botApiPeerId, peerKindDisplay),
		botApiPeerId);

	const auto sender = item->from();
	auto bareSenderId = uint64(0);
	if (peerIsUser(sender->id)) {
		bareSenderId = peerToUser(sender->id).bare;
	} else if (peerIsChat(sender->id)) {
		bareSenderId = peerToChat(sender->id).bare;
	} else if (peerIsChannel(sender->id)) {
		bareSenderId = peerToChannel(sender->id).bare;
	}
	json.insert(u"sender_id"_q, QString::number(bareSenderId));
	json.insert(u"sender_name"_q, sender->name());
	pushRow(
		Spark::Tr("Sender ID", "ID отправителя", "Absender-ID"),
		u"%1 (%2)"_q.arg(bareSenderId).arg(sender->name()),
		QString::number(bareSenderId));

	auto dcId = int32(0);
	if (const auto media = item->media()) {
		if (const auto document = media->document()) {
			dcId = document->videoPreloadLocation().dcId();
			if (!dcId) {
				dcId = ExtractDownloadLocationDc(
					document->thumbnailLocation().file());
			}
		} else if (const auto photo = media->photo()) {
			dcId = ExtractDownloadLocationDc(
				photo->location(Data::PhotoSize::Large).file());
			if (!dcId) {
				dcId = ExtractDownloadLocationDc(
					photo->location(Data::PhotoSize::Thumbnail).file());
			}
		}
	}
	if (!dcId) {
		dcId = ExtractDownloadLocationDc(sender->userpicLocation().file());
	}
	if (!dcId) {
		dcId = ExtractDownloadLocationDc(peer->userpicLocation().file());
	}
	if (dcId > 0) {
		json.insert(u"dc_id"_q, dcId);
	}
	pushRow(
		Spark::Tr("Datacenter", "Дата-центр", "Rechenzentrum"),
		FormatDcWithRegion(dcId),
		(dcId > 0)
			? QString::number(dcId)
			: Spark::Tr("Unknown", "Неизвестно", "Unbekannt"));

	const auto sentDate = item->date();
	if (sentDate > 0) {
		json.insert(u"date_unix"_q, static_cast<qint64>(sentDate));
		pushRow(
			Spark::Tr("Sent Date", "Дата отправки", "Sendedatum"),
			FormatTimestampValue(sentDate),
			QString::number(sentDate));
	}
	if (const auto edited = item->Get<HistoryMessageEdited>()
		; edited && edited->date > 0) {
		json.insert(u"edit_date_unix"_q, static_cast<qint64>(edited->date));
		pushRow(
			Spark::Tr("Edited Date", "Дата изменения", "Bearbeitungsdatum"),
			FormatTimestampValue(edited->date),
			QString::number(edited->date));
	}
	if (item->isSparkDeleted()) {
		const auto deletedAt = static_cast<TimeId>(item->sparkDeletedAt());
		json.insert(u"spark_deleted"_q, true);
		json.insert(u"deleted_date_unix"_q, static_cast<qint64>(deletedAt));
		pushRow(
			Spark::Tr("Deleted Date", "Дата удаления", "Löschdatum"),
			deletedAt > 0
				? FormatTimestampValue(deletedAt)
				: Spark::Tr(
					"Retained by Spark Anti-Delete",
					"Сохранено Spark Anti-Delete",
					"Von Spark Anti-Delete behalten"),
			deletedAt > 0 ? QString::number(deletedAt) : u"true"_q);
	}

	const auto viewsCount = item->viewsCount();
	if (viewsCount >= 0) {
		json.insert(u"views"_q, viewsCount);
		pushRow(
			Spark::Tr("Views", "Просмотры", "Aufrufe"),
			QString::number(viewsCount),
			QString::number(viewsCount));
	}
	if (const auto viewsInfo = item->Get<HistoryMessageViews>()
		; viewsInfo && viewsInfo->forwardsCount > 0) {
		json.insert(u"forwards"_q, viewsInfo->forwardsCount);
		pushRow(
			Spark::Tr("Forwards", "Пересылки", "Weiterleitungen"),
			QString::number(viewsInfo->forwardsCount),
			QString::number(viewsInfo->forwardsCount));
	}

	if (const auto replyTo = item->replyToId()) {
		json.insert(u"reply_to_msg_id"_q, static_cast<qint64>(replyTo.bare));
		pushRow(
			Spark::Tr("Reply-To ID", "ID ответа", "Antwort-auf-ID"),
			QString::number(replyTo.bare),
			QString::number(replyTo.bare));
	}
	if (const auto topicRoot = item->topicRootId()) {
		json.insert(u"topic_root_id"_q, static_cast<qint64>(topicRoot.bare));
		pushRow(
			Spark::Tr("Topic Root ID", "ID темы", "Themen-ID"),
			QString::number(topicRoot.bare),
			QString::number(topicRoot.bare));
	}

	const auto &original = item->originalText();
	json.insert(u"text_length"_q, static_cast<int>(original.text.size()));
	std::map<QString, int> entityCounts;
	QJsonArray entitiesJson;
	for (const auto &entity : original.entities) {
		const auto typeName = EntityTypeName(entity.type());
		++entityCounts[typeName];
		QJsonObject entObj;
		entObj.insert(u"type"_q, typeName);
		entObj.insert(u"offset"_q, entity.offset());
		entObj.insert(u"length"_q, entity.length());
		entitiesJson.append(entObj);
	}
	json.insert(u"entities_count"_q, static_cast<int>(original.entities.size()));
	json.insert(u"entities"_q, entitiesJson);
	if (original.entities.empty()) {
		pushRow(
			Spark::Tr("Entities", "Разметка текста", "Entitäten"),
			Spark::Tr(
				"0 (Text length: %1)",
				"0 (длина текста: %1)",
				"0 (Textlänge: %1)").arg(original.text.size()),
			u"0"_q);
	} else {
		QStringList breakdown;
		for (const auto &[name, count] : entityCounts) {
			breakdown.push_back(u"%1 ×%2"_q.arg(name).arg(count));
		}
		const auto summary = u"%1 (%2)"_q
			.arg(original.entities.size())
			.arg(breakdown.join(u", "_q));
		pushRow(
			Spark::Tr("Entities", "Разметка текста", "Entitäten"),
			summary,
			summary);
	}

	if (const auto media = item->media()) {
		QJsonObject mediaJson;
		if (const auto document = media->document()) {
			const auto docIdStr = QString::number(document->id);
			mediaJson.insert(u"kind"_q, u"document"_q);
			mediaJson.insert(u"id"_q, docIdStr);
			mediaJson.insert(u"mime_type"_q, document->mimeString());
			mediaJson.insert(u"filename"_q, document->filename());
			mediaJson.insert(u"size_bytes"_q, static_cast<qint64>(document->size));
			pushRow(
				Spark::Tr("Document ID", "ID документа", "Dokument-ID"),
				docIdStr,
				docIdStr);
			if (!document->mimeString().isEmpty()) {
				pushRow(
					Spark::Tr("MIME Type", "MIME-тип", "MIME-Typ"),
					document->mimeString(),
					document->mimeString());
			}
			if (!document->filename().isEmpty()) {
				pushRow(
					Spark::Tr("File Name", "Имя файла", "Dateiname"),
					document->filename(),
					document->filename());
			}
			if (document->size > 0) {
				pushRow(
					Spark::Tr("File Size", "Размер файла", "Dateigröße"),
					Spark::Tr("%1 (%2 bytes)", "%1 (%2 байт)", "%1 (%2 Bytes)")
						.arg(::Ui::FormatSizeText(document->size))
						.arg(document->size),
					QString::number(document->size));
			}
			if (!document->dimensions.isEmpty()) {
				const auto dims = u"%1×%2"_q
					.arg(document->dimensions.width())
					.arg(document->dimensions.height());
				mediaJson.insert(u"width"_q, document->dimensions.width());
				mediaJson.insert(u"height"_q, document->dimensions.height());
				pushRow(
					Spark::Tr("Dimensions", "Разрешение", "Abmessungen"),
					dims,
					dims);
			}
		} else if (const auto photo = media->photo()) {
			const auto photoIdStr = QString::number(photo->id);
			const auto dims = u"%1×%2"_q.arg(photo->width()).arg(photo->height());
			const auto bytes = photo->imageByteSize(Data::PhotoSize::Large);
			mediaJson.insert(u"kind"_q, u"photo"_q);
			mediaJson.insert(u"id"_q, photoIdStr);
			mediaJson.insert(u"width"_q, photo->width());
			mediaJson.insert(u"height"_q, photo->height());
			pushRow(
				Spark::Tr("Photo ID", "ID фото", "Foto-ID"),
				photoIdStr,
				photoIdStr);
			pushRow(
				Spark::Tr("Dimensions", "Разрешение", "Abmessungen"),
				dims,
				dims);
			if (bytes > 0) {
				mediaJson.insert(u"size_bytes"_q, bytes);
				pushRow(
					Spark::Tr("Photo Size", "Размер фото", "Fotogröße"),
					Spark::Tr("%1 (%2 bytes)", "%1 (%2 байт)", "%1 (%2 Bytes)")
						.arg(::Ui::FormatSizeText(bytes))
						.arg(bytes),
					QString::number(bytes));
			}
		}
		if (!mediaJson.isEmpty()) {
			json.insert(u"media"_q, mediaJson);
		}
	}

	const auto formattedJson = QString::fromUtf8(
		QJsonDocument(json).toJson(QJsonDocument::Indented));

	controller->show(Box([=](not_null<::Ui::GenericBox*> box) {
		box->setTitle(Spark::TrValue(
			"Message Details",
			"Сведения о сообщении",
			"Nachrichtendetails"));
		box->setWidth(st::boxWideWidth);

		const auto container = box->verticalLayout();
		::Ui::AddSubsectionTitle(
			container,
			Spark::TrValue(
				"Click any row to copy",
				"Нажмите на строку, чтобы скопировать",
				"Auf eine Zeile klicken zum Kopieren"));

		for (const auto &row : rows) {
			const auto button = container->add(object_ptr<::Ui::SettingsButton>(
				container,
				rpl::single(u"%1: %2"_q.arg(row.label, row.displayValue)),
				st::defaultSettingsButton));
			button->setClickedCallback([=, label = row.label, value = row.copyValue] {
				QGuiApplication::clipboard()->setText(value);
				box->showToast(Spark::Tr(
					"%1 copied to clipboard.",
					"%1 скопировано в буфер обмена.",
					"%1 in die Zwischenablage kopiert.").arg(label));
			});
		}

		box->addLeftButton(
			Spark::TrValue("Copy JSON", "Копировать JSON", "JSON kopieren"),
			[=] {
				QGuiApplication::clipboard()->setText(formattedJson);
				box->showToast(Spark::Tr(
					"Message JSON copied to clipboard.",
					"JSON сообщения скопирован в буфер обмена.",
					"Nachrichten-JSON in die Zwischenablage kopiert."));
			});

		box->addButton(
			Spark::TrValue("Close", "Закрыть", "Schließen"),
			[=] {
				box->closeBox();
			});
	}), ::Ui::LayerOption::KeepOther);
}

void RepeatSparkMessage(
		not_null<Window::SessionController*> controller,
		FullMsgId itemId) {
	const auto item = controller->session().data().message(itemId);
	if (!item
		|| !item->isRegular()
		|| item->isService()
		|| item->isSending()
		|| item->hasFailed()) {
		return;
	}

	const auto history = item->history();
	const auto peer = history->peer;
	const auto thread = item->topic()
		? static_cast<Data::Thread*>(item->topic())
		: item->savedSublist()
		? static_cast<Data::Thread*>(item->savedSublist())
		: static_cast<Data::Thread*>(history.get());

	if (!Data::CanSend(thread, item->requiredSendRight())) {
		controller->showToast(Spark::Tr(
			"You cannot send this message in this chat.",
			"Вы не можете отправить это сообщение в этот чат.",
			"Du kannst diese Nachricht in diesem Chat nicht senden."));
		return;
	}
	if (peer->slowmodeSecondsLeft() > 0) {
		controller->showToast(Spark::Tr(
			"Slow mode is active in this chat.",
			"В этом чате включён медленный режим.",
			"In diesem Chat ist der langsame Modus aktiv."));
		return;
	}

	auto action = Api::SendAction(thread);
	action.clearDraft = false;
	if (const auto sublistPeer = item->sublistPeerId()) {
		action.replyTo.monoforumPeerId = sublistPeer;
	}
	if (const auto replyTo = item->replyToId()) {
		action.replyTo.messageId = FullMsgId(peer->id, replyTo);
		if (item->topic()) {
			action.replyTo.topicRootId = item->topicRootId();
		}
	}

	auto message = Api::MessageToSend(action);
	const auto &original = item->originalText();
	message.textWithTags = {
		original.text,
		TextUtilities::ConvertEntitiesToTextTags(original.entities),
	};

	if (const auto media = item->media()) {
		if (const auto document = media->document(); document && !document->isNull()) {
			Api::SendExistingDocument(std::move(message), document);
			return;
		}
		if (const auto photo = media->photo(); photo && !photo->isNull()) {
			Api::SendExistingPhoto(std::move(message), photo);
			return;
		}
		if (!media->webpage() && message.textWithTags.text.trimmed().isEmpty()) {
			controller->showToast(Spark::Tr(
				"This media type cannot be repeated directly.",
				"Этот тип медиа нельзя повторить напрямую.",
				"Dieser Medientyp kann nicht direkt wiederholt werden."));
			return;
		}
	}

	if (message.textWithTags.text.trimmed().isEmpty()) {
		return;
	}
	controller->session().api().sendMessage(std::move(message));
}

void AddSparkMessageContextActions(
		not_null<::Ui::PopupMenu*> menu,
		not_null<Window::SessionController*> controller,
		not_null<HistoryItem*> item) {
	if (SparkSettings::streamerMode()) {
		return;
	}

	const auto accountId = static_cast<AccountId>(
		controller->session().userId().bare);
	const auto peerId = static_cast<PeerId>(item->history()->peer->id.value);
	const auto msgId = static_cast<MsgId>(item->id.bare);
	const auto itemId = item->fullId();
	const auto controllerWeak = base::make_weak(controller.get());

	if (!menu->empty()) {
		menu->addSeparator();
	}

	const auto media = item->media();
	const auto document = media ? media->document() : nullptr;
	if (document
		&& (document->isVoiceMessage() || document->isVideoMessage())
		&& SparkSettings::voiceTranscriptionEnabled()) {
		menu->addAction(
			Spark::Tr(
				"Transcribe Voice",
				"Расшифровать голос",
				"Sprache transkribieren"),
			[=] {
				if (const auto strong = controllerWeak.get()) {
					ShowSparkItemTranscription(strong, itemId);
				}
			},
			&st::menuIconSoundOn);
	}

	const auto messageText = ExtractMessageOrGroupText(item);
	if (!messageText.isEmpty()) {
		auto aiMenu = std::make_unique<::Ui::PopupMenu>(
			menu,
			st::popupMenuWithIcons);
		const auto defaultLang = EffectiveTargetLanguage();
		const auto defaultLangDisplay = DisplayAiLanguageName(defaultLang);

		aiMenu->addAction(
			Spark::Tr("Translate (%1)", "Перевести (%1)", "Übersetzen (%1)")
				.arg(defaultLangDisplay),
			[=] {
				if (const auto strong = controllerWeak.get()) {
					ShowSparkMessageAiAction(
						strong,
						messageText,
						u"translate"_q,
						defaultLang);
				}
			},
			&st::menuIconTranslate);

		auto translateToMenu = std::make_unique<::Ui::PopupMenu>(
			aiMenu.get(),
			st::popupMenuWithIcons);
		for (const auto *langRaw : kAiLanguages) {
			const auto lang = QString::fromUtf8(langRaw);
			const auto displayLang = DisplayAiLanguageName(lang);
			translateToMenu->addAction(displayLang, [=] {
				if (const auto strong = controllerWeak.get()) {
					ShowSparkMessageAiAction(
						strong,
						messageText,
						u"translate"_q,
						lang);
				}
			});
		}
		aiMenu->addAction(
			Spark::Tr("Translate to...", "Перевести на...", "Übersetzen in..."),
			std::move(translateToMenu),
			&st::menuIconTranslate);

		aiMenu->addAction(
			Spark::Tr("Summarize", "Пересказать", "Zusammenfassen"),
			[=] {
				if (const auto strong = controllerWeak.get()) {
					ShowSparkMessageAiAction(
						strong,
						messageText,
						u"summarize"_q);
				}
			},
			&st::menuIconArticle);

		aiMenu->addAction(
			Spark::Tr("Explain", "Объяснить", "Erklären"),
			[=] {
				if (const auto strong = controllerWeak.get()) {
					ShowSparkMessageAiAction(
						strong,
						messageText,
						u"explain"_q);
				}
			},
			&st::menuIconFaq);

		menu->addAction(
			u"Spark AI"_q,
			std::move(aiMenu),
			&st::menuIconBot);
	}

	const auto thread = item->topic()
		? static_cast<Data::Thread*>(item->topic())
		: item->savedSublist()
		? static_cast<Data::Thread*>(item->savedSublist())
		: static_cast<Data::Thread*>(item->history().get());
	const auto canRepeatContent = [&] {
		if (!item->isRegular()
			|| item->isService()
			|| item->isSending()
			|| item->hasFailed()
			|| item->isScheduled()) {
			return false;
		}
		if (!Data::CanSend(thread, item->requiredSendRight())) {
			return false;
		}
		if (media) {
			if ((document && !document->isNull())
				|| (media->photo() && !media->photo()->isNull())) {
				return true;
			}
			if (!media->webpage()) {
				return !item->originalText().text.trimmed().isEmpty();
			}
		}
		return !item->originalText().text.trimmed().isEmpty();
	}();

	if (canRepeatContent) {
		menu->addAction(
			Spark::Tr("Repeat (+1)", "Повторить (+1)", "Wiederholen (+1)"),
			[=] {
				if (const auto strong = controllerWeak.get()) {
					RepeatSparkMessage(strong, itemId);
				}
			},
			&st::menuIconSend);
	}

	menu->addAction(
		Spark::Tr(
			"Edit && Delete History",
			"История изменений и удалений",
			"Bearbeitungs- && Löschverlauf"),
		[=] {
			if (const auto strong = controllerWeak.get()) {
				RevisionsBox::Show(
					strong->widget().get(),
					accountId,
					peerId,
					msgId);
			}
		},
		&st::menuIconRestore);

	menu->addAction(
		Spark::Tr(
			"Message Details",
			"Сведения о сообщении",
			"Nachrichtendetails"),
		[=] {
			if (const auto strong = controllerWeak.get()) {
				ShowSparkMessageMetadataBox(strong, itemId);
			}
		},
		&st::menuIconInfo);

	QJsonObject pluginContext;
	pluginContext.insert(u"account_id"_q, QString::number(accountId));
	pluginContext.insert(u"peer_id"_q, QString::number(peerId));
	pluginContext.insert(u"msg_id"_q, QString::number(msgId));
	for (const auto &action
		: Plugins::PythonEngine::instance().cachedMenuItems(accountId)) {
		if (action.menuType == u"MESSAGE_CONTEXT_MENU"_q) {
			menu->addAction(
				action.text,
				crl::guard(controller, [action, pluginContext] {
					Plugins::PythonEngine::instance().requestMenu(
						action,
						pluginContext);
				}),
				&st::menuIconExperimental);
		}
	}
}

#endif

} // namespace Spark::Ui
