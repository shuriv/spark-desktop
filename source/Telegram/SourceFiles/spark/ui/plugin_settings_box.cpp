#include "spark/ui/plugin_settings_box.h"

#include "spark/plugins/spark_plugin_engine.h"
#include "spark/spark_host.h"
#include "spark/spark_i18n.h"
#include "spark/spark_settings.h"

#include <QtCore/QJsonArray>
#include <QtCore/QPointer>

#include <algorithm>
#include <memory>
#include <utility>
#include <vector>

#if defined(SPARK_DESKTOP_BUILD)
#include "apiwrap.h"
#include "boxes/abstract_box.h"
#include "core/application.h"
#include "core/file_utilities.h"
#include "data/data_channel.h"
#include "data/data_document.h"
#include "data/data_document_media.h"
#include "data/data_file_origin.h"
#include "data/data_session.h"
#include "main/main_account.h"
#include "main/main_session.h"
#include "settings.h"
#include "settings/settings_common.h"
#include "ui/boxes/confirm_box.h"
#include "ui/boxes/single_choice_box.h"
#include "ui/layers/generic_box.h"
#include "ui/toast/toast.h"
#include "ui/vertical_list.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/checkbox.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/widgets/labels.h"
#include "ui/widgets/popup_menu.h"
#include "ui/wrap/vertical_layout.h"
#include "window/window_controller.h"
#include "window/window_session_controller.h"
#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "styles/style_settings.h"
#include "styles/style_widgets.h"

#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QRegularExpression>
#include <QtCore/QSet>
#include <QtCore/QUrl>
#include <QtGui/QClipboard>
#include <QtGui/QContextMenuEvent>
#include <QtGui/QCursor>
#include <QtGui/QGuiApplication>
#include <QtNetwork/QNetworkAccessManager>
#include <QtNetwork/QNetworkReply>
#include <QtNetwork/QNetworkRequest>

#include <map>
#include <set>
#else // SPARK_DESKTOP_BUILD
#include <QtWidgets/QCheckBox>
#include <QtWidgets/QComboBox>
#include <QtWidgets/QFrame>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QListWidget>
#include <QtWidgets/QMessageBox>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QVBoxLayout>
#endif // SPARK_DESKTOP_BUILD

namespace Spark::Ui {

#if defined(SPARK_DESKTOP_BUILD)
namespace {

[[nodiscard]] AccountId ResolvePluginAccountId(
		QWidget *parent,
		AccountId explicitAccountId) {
	if (explicitAccountId != 0) {
		return explicitAccountId;
	}
	if (parent && Core::IsAppLaunched()) {
		if (const auto window = Core::App().findWindow(parent)) {
			if (const auto sessionController = window->sessionController()) {
				return static_cast<AccountId>(
					sessionController->session().userId().bare);
			}
		}
	}
	return host().activeAccountId();
}

void ShowBoxLayer(QWidget *parent, object_ptr<::Ui::BoxContent> box) {
	if (parent && Core::IsAppLaunched()) {
		if (const auto window = Core::App().findWindow(parent)) {
			window->show(std::move(box), ::Ui::LayerOption::KeepOther);
			return;
		}
	}
	::Ui::show(std::move(box), ::Ui::LayerOption::KeepOther);
}

[[nodiscard]] QString ProfileLabel(CompatProfile profile) {
	switch (profile) {
	case CompatProfile::DesktopCompatible:
		return Spark::Tr("Desktop compatible", "Совместим с ПК", "Desktop-kompatibel");
	case CompatProfile::PartialShim:
		return Spark::Tr("Desktop shim", "Адаптация для ПК", "Desktop-Shim");
	case CompatProfile::AndroidUiOnly:
		return Spark::Tr("Android UI skipped", "Android UI пропущен", "Android-UI übersprungen");
	case CompatProfile::Rejected:
		return Spark::Tr("Unsupported", "Не поддерживается", "Nicht unterstützt");
	}
	return Spark::Tr("Unknown", "Неизвестно", "Unbekannt");
}

[[nodiscard]] bool IsPluginLoaded(
		const QString &pluginId,
		AccountId accountId) {
	if (accountId != 0) {
		return Plugins::PythonEngine::instance().isPluginLoaded(
			accountId,
			pluginId);
	}
	return false;
}

[[nodiscard]] Window::SessionController *ResolveSessionController(
		Window::SessionController *controller,
		QWidget *parent) {
	if (controller) {
		return controller;
	}
	if (parent && Core::IsAppLaunched()) {
		if (const auto window = Core::App().findWindow(parent)) {
			return window->sessionController();
		}
	}
	return nullptr;
}

[[nodiscard]] Main::Session *ResolveActiveSession(
		Window::SessionController *controller) {
	if (controller) {
		return &controller->session();
	}
	if (Core::IsAppLaunched()) {
		return Core::App().maybePrimarySession();
	}
	return nullptr;
}

void PromptTrustAndEnablePlugin(
		not_null<::Ui::BoxContent*> hostBox,
		const PluginMeta &meta,
		AccountId accountId,
		Fn<void(const QString &status)> onStatus = nullptr,
		Fn<void(bool ok)> onDone = nullptr) {
	if (!accountId || !meta.enabled()) {
		if (onDone) {
			onDone(false);
		}
		return;
	}
	const auto confirmText = Spark::Tr(
		"Enable \"%1\" (v%2)?\n\n"
		"This executes Python code with your user, file, and "
		"network permissions (not sandboxed). Enable only "
		"code you reviewed and trust.",
		"Включить «%1» (v%2)?\n\n"
		"Плагин выполняет код Python с вашими правами на файлы и "
		"сеть (без песочницы). Включайте только проверенный код, "
		"которому доверяете.",
		"„%1“ (v%2) aktivieren?\n\n"
		"Dadurch wird Python-Code mit Ihren Benutzer-, Datei- und "
		"Netzwerkrechten ausgeführt (ohne Sandbox). Aktivieren Sie "
		"nur geprüften Code, dem Sie vertrauen.")
		.arg(meta.name, meta.version);

	const auto weakBox = base::make_weak(hostBox.get());
	hostBox->getDelegate()->show(::Ui::MakeConfirmBox({
		.text = confirmText,
		.confirmed = crl::guard(hostBox.get(), [=](Fn<void()> close) {
			close();
			const auto activateOnWorker = crl::guard(hostBox.get(), [=] {
				if (onStatus) {
					onStatus(Spark::Tr(
						"Activating %1…",
						"Активация %1…",
						"%1 wird aktiviert…").arg(meta.name));
				}
				Plugins::PythonEngine::instance().requestLoad(
					meta,
					accountId,
					[weakBox, name = meta.name, onStatus, onDone](bool ok) {
						if (!weakBox) {
							return;
						}
						const auto msg = ok
							? Spark::Tr(
								"Enabled %1.",
								"Плагин %1 включён.",
								"%1 aktiviert.").arg(name)
							: Spark::Tr(
								"Failed to enable %1.",
								"Не удалось включить %1.",
								"Aktivierung von %1 fehlgeschlagen.").arg(name);
						if (onStatus) {
							onStatus(msg);
						}
						weakBox->showToast(msg);
						if (onDone) {
							onDone(ok);
						}
					});
			});
			if (!meta.requirements.isEmpty()) {
				const auto reqMsg = Spark::Tr(
					"Installing requirements for %1…",
					"Установка зависимостей для %1…",
					"Abhängigkeiten für %1 werden installiert…")
					.arg(meta.name);
				if (onStatus) {
					onStatus(reqMsg);
				}
				const auto metaCopy = meta;
				crl::async([weakBox, metaCopy, activateOnWorker, onStatus, onDone] {
					const auto reqOk = Plugins::PythonEngine::instance()
						.installRequirements(metaCopy);
					crl::on_main(weakBox, [weakBox, reqOk, name = metaCopy.name, activateOnWorker, onStatus, onDone] {
						if (!reqOk) {
							const auto errMsg = Spark::Tr(
								"Failed to install pip requirements for %1.",
								"Не удалось установить pip-зависимости для %1.",
								"Installation der pip-Abhängigkeiten für %1 fehlgeschlagen.")
								.arg(name);
							if (onStatus) {
								onStatus(errMsg);
							}
							weakBox->showToast(errMsg);
							if (onDone) {
								onDone(false);
							}
							return;
						}
						activateOnWorker();
					});
				});
			} else {
				activateOnWorker();
			}
		}),
		.cancelled = crl::guard(hostBox.get(), [=](Fn<void()> close) {
			close();
			if (onDone) {
				onDone(false);
			}
		}),
		.confirmText = Spark::Tr(
			"Trust & Enable",
			"Доверять и включить",
			"Vertrauen & aktivieren"),
		.title = Spark::Tr(
			"Trust Python Plugin",
			"Доверие плагину Python",
			"Python-Plugin vertrauen"),
	}));
}

// ---------------------------------------------------------------------------
// In-App @exteraPluginsSup Plugin Marketplace
// ---------------------------------------------------------------------------

constexpr auto kMarketplaceChannelUsername = "exteraPluginsSup";

struct MarketplaceCategoryDef {
	const char *id;
	const char *en;
	const char *ru;
	const char *de;
};

constexpr MarketplaceCategoryDef kMarketplaceCategories[] = {
	{ "All", "All", "Все", "Alle" },
	{ "Chats", "Chats", "Чаты", "Chats" },
	{ "Tools", "Tools", "Инструменты", "Werkzeuge" },
	{ "Media", "Media", "Медиа", "Medien" },
	{ "Appearance", "Appearance", "Оформление", "Darstellung" },
	{ "Privacy", "Privacy", "Приватность", "Datenschutz" },
	{ "Integrations", "Integrations", "Интеграции", "Integrationen" },
	{ "Fun", "Fun", "Развлечения", "Spaß" },
};

[[nodiscard]] QString MarketplaceCategoryLabel(const QString &id) {
	for (const auto &cat : kMarketplaceCategories) {
		if (id == QLatin1String(cat.id)) {
			return Spark::Tr(cat.en, cat.ru, cat.de);
		}
	}
	return id;
}

[[nodiscard]] bool IsSupportedPluginExtension(const QString &filename) {
	const auto lower = filename.trimmed().toLower();
	return lower.endsWith(u".plugin"_q)
		|| lower.endsWith(u".elyx"_q)
		|| lower.endsWith(u".eaf"_q);
}

[[nodiscard]] QString PluginExtensionBadge(const QString &filename) {
	const auto lower = filename.trimmed().toLower();
	if (lower.endsWith(u".elyx"_q)) {
		return u".elyx"_q;
	}
	if (lower.endsWith(u".eaf"_q)) {
		return u".eaf"_q;
	}
	if (lower.endsWith(u".py"_q)) {
		return u".py"_q;
	}
	return u".plugin"_q;
}

[[nodiscard]] QString SafePluginFilename(
		const QString &rawName,
		int32 msgId) {
	auto name = QFileInfo(rawName.trimmed()).fileName();
	static const auto kUnsafeChars = QRegularExpression(
		u"[<>:\"/\\\\|?*\\x00-\\x1F]"_q);
	name.replace(kUnsafeChars, u"_"_q);
	name = name.trimmed();
	if (name.isEmpty() || name == u"."_q || name == u".."_q) {
		return u"plugin_%1.plugin"_q.arg(msgId);
	}
	if (!IsSupportedPluginExtension(name) && !name.toLower().endsWith(u".py"_q)) {
		name += u".plugin"_q;
	}
	if (QFileInfo(name).completeBaseName().trimmed().isEmpty()) {
		name = u"plugin_%1%2"_q.arg(msgId).arg(PluginExtensionBadge(name));
	}
	return name;
}

[[nodiscard]] QString ExtractVersionToken(const QString &raw) {
	const auto text = raw.trimmed();
	if (text.isEmpty()) {
		return QString();
	}
	static const auto kVersionRe = QRegularExpression(
		u"(?:^|[^A-Za-z0-9])v?(\\d+(?:\\.\\d+)+(?:[-._+][A-Za-z0-9.-]+)?)"_q,
		QRegularExpression::CaseInsensitiveOption);
	QString token;
	if (const auto m = kVersionRe.match(text); m.hasMatch()) {
		token = m.captured(1);
	} else {
		static const auto kSingleVerRe = QRegularExpression(
			u"^v?(\\d+(?:[-._][A-Za-z0-9.-]+)?)$"_q,
			QRegularExpression::CaseInsensitiveOption);
		if (const auto m2 = kSingleVerRe.match(text); m2.hasMatch()) {
			token = m2.captured(1);
		}
	}
	while (!token.isEmpty()
		&& (token.endsWith(u'.') || token.endsWith(u'-') || token.endsWith(u'_'))) {
		token.chop(1);
	}
	return token;
}

// Returns -1 if installed < remote, 0 if equal, +1 if installed > remote.
[[nodiscard]] int ComparePluginVersions(
		const QString &installed,
		const QString &remote) {
	struct ParsedVersion {
		std::vector<int> core;
		QString prerelease;
	};
	const auto parse = [](QString raw) -> ParsedVersion {
		ParsedVersion out;
		raw = raw.trimmed();
		static const auto kLeading = QRegularExpression(
			u"^(?:>=|<=|==|~=|!=|>|<|=|\\s|v|V)+"_q);
		raw.remove(kLeading);
		if (const auto plus = raw.indexOf(u'+'); plus >= 0) {
			raw = raw.left(plus);
		}
		QString corePart = raw;
		if (const auto dash = raw.indexOf(u'-'); dash >= 0) {
			corePart = raw.left(dash);
			out.prerelease = raw.mid(dash + 1).trimmed();
		}
		static const auto kSep = QRegularExpression(u"[._]"_q);
		const auto tokens = corePart.split(kSep, Qt::SkipEmptyParts);
		for (const auto &tok : tokens) {
			QString digits;
			int i = 0;
			for (; i < tok.size() && tok[i].isDigit(); ++i) {
				digits.append(tok[i]);
			}
			bool ok = false;
			const int num = digits.isEmpty() ? 0 : digits.toInt(&ok);
			out.core.push_back(ok ? num : 0);
			if (i < tok.size() && out.prerelease.isEmpty()) {
				out.prerelease = tok.mid(i).trimmed();
			}
		}
		return out;
	};

	auto left = parse(installed);
	auto right = parse(remote);
	const auto count = std::max(left.core.size(), right.core.size());
	left.core.resize(count, 0);
	right.core.resize(count, 0);
	for (std::size_t i = 0; i < count; ++i) {
		if (left.core[i] < right.core[i]) {
			return -1;
		}
		if (left.core[i] > right.core[i]) {
			return 1;
		}
	}
	if (left.prerelease.isEmpty() && right.prerelease.isEmpty()) {
		return 0;
	}
	if (left.prerelease.isEmpty()) {
		return 1;
	}
	if (right.prerelease.isEmpty()) {
		return -1;
	}
	static const auto kPreSep = QRegularExpression(u"[.\\-_]"_q);
	const auto lParts = left.prerelease.split(kPreSep, Qt::SkipEmptyParts);
	const auto rParts = right.prerelease.split(kPreSep, Qt::SkipEmptyParts);
	const auto preCount = std::min(lParts.size(), rParts.size());
	for (qsizetype i = 0; i < preCount; ++i) {
		bool lOk = false;
		bool rOk = false;
		const auto lNum = lParts[i].toInt(&lOk);
		const auto rNum = rParts[i].toInt(&rOk);
		if (lOk && rOk) {
			if (lNum < rNum) {
				return -1;
			}
			if (lNum > rNum) {
				return 1;
			}
		} else {
			const auto cmp = QString::compare(
				lParts[i],
				rParts[i],
				Qt::CaseInsensitive);
			if (cmp < 0) {
				return -1;
			}
			if (cmp > 0) {
				return 1;
			}
		}
	}
	if (lParts.size() < rParts.size()) {
		return -1;
	}
	if (lParts.size() > rParts.size()) {
		return 1;
	}
	return 0;
}

[[nodiscard]] QString NormalizePluginStem(const QString &filename) {
	return QFileInfo(filename.trimmed()).completeBaseName().trimmed().toLower();
}

[[nodiscard]] QString StripVersionSuffixFromStem(QString stem) {
	static const auto kTrailingVer = QRegularExpression(
		u"[-_\\s]*v?\\d+(?:\\.\\d+)+(?:[-._][A-Za-z0-9]+)?$"_q,
		QRegularExpression::CaseInsensitiveOption);
	stem.remove(kTrailingVer);
	while (!stem.isEmpty() && (stem.endsWith(u'_') || stem.endsWith(u'-') || stem.endsWith(u' '))) {
		stem.chop(1);
	}
	return stem.trimmed().toLower();
}

[[nodiscard]] QString FormatFileSizeText(int64 bytes) {
	if (bytes <= 0) {
		return QString();
	}
	if (bytes < 1024) {
		return u"%1 B"_q.arg(bytes);
	}
	if (bytes < 1024 * 1024) {
		return u"%1 KB"_q.arg(bytes / 1024.0, 0, 'f', 1);
	}
	return u"%1 MB"_q.arg(bytes / (1024.0 * 1024.0), 0, 'f', 2);
}

[[nodiscard]] QString DecodeHtmlEntities(QString text) {
	text.replace(u"&nbsp;"_q, u" "_q);
	text.replace(u"&amp;"_q, u"&"_q);
	text.replace(u"&lt;"_q, u"<"_q);
	text.replace(u"&gt;"_q, u">"_q);
	text.replace(u"&quot;"_q, u"\""_q);
	text.replace(u"&#39;"_q, u"'"_q);
	text.replace(u"&#039;"_q, u"'"_q);
	text.replace(u"&apos;"_q, u"'"_q);

	static const auto kHexEntity = QRegularExpression(u"&#x([0-9A-Fa-f]+);"_q);
	auto hexMatch = kHexEntity.globalMatch(text);
	QVector<std::pair<QString, QString>> replacements;
	while (hexMatch.hasNext()) {
		const auto m = hexMatch.next();
		bool ok = false;
		const auto code = m.captured(1).toUInt(&ok, 16);
		if (ok && code > 0) {
			const auto c32 = static_cast<char32_t>(code);
			replacements.push_back({
				m.captured(0),
				(code > 0xFFFF)
					? QString::fromUcs4(&c32, 1)
					: QString(QChar(static_cast<ushort>(code))),
			});
		}
	}
	for (const auto &[from, to] : replacements) {
		text.replace(from, to);
	}

	static const auto kDecEntity = QRegularExpression(u"&#([0-9]+);"_q);
	auto decMatch = kDecEntity.globalMatch(text);
	replacements.clear();
	while (decMatch.hasNext()) {
		const auto m = decMatch.next();
		bool ok = false;
		const auto code = m.captured(1).toUInt(&ok, 10);
		if (ok && code > 0) {
			const auto c32 = static_cast<char32_t>(code);
			replacements.push_back({
				m.captured(0),
				(code > 0xFFFF)
					? QString::fromUcs4(&c32, 1)
					: QString(QChar(static_cast<ushort>(code))),
			});
		}
	}
	for (const auto &[from, to] : replacements) {
		text.replace(from, to);
	}
	return text;
}

[[nodiscard]] QString HtmlToPlainText(QString html) {
	static const auto kBrRe = QRegularExpression(
		u"<br\\s*/?>|</p\\s*>|</div\\s*>"_q,
		QRegularExpression::CaseInsensitiveOption);
	html.replace(kBrRe, u"\n"_q);
	static const auto kTagRe = QRegularExpression(u"<[^>]*>"_q);
	html.remove(kTagRe);
	html = DecodeHtmlEntities(std::move(html));
	html.replace(u"\r\n"_q, u"\n"_q);
	return html.trimmed();
}

[[nodiscard]] QString ExtractDivInnerHtml(
		const QString &block,
		const QString &classNeedle,
		int fromPos = 0) {
	const auto needlePos = block.indexOf(classNeedle, fromPos);
	if (needlePos < 0) {
		return QString();
	}
	const auto tagStart = block.lastIndexOf(u"<div"_q, needlePos, Qt::CaseInsensitive);
	if (tagStart < 0) {
		return QString();
	}
	const auto openEnd = block.indexOf(u'>', needlePos);
	if (openEnd < 0) {
		return QString();
	}
	auto depth = 1;
	auto pos = openEnd + 1;
	while (pos < block.size() && depth > 0) {
		const auto nextOpen = block.indexOf(u"<div"_q, pos, Qt::CaseInsensitive);
		const auto nextClose = block.indexOf(u"</div"_q, pos, Qt::CaseInsensitive);
		if (nextClose < 0) {
			break;
		}
		if (nextOpen >= 0 && nextOpen < nextClose) {
			++depth;
			pos = nextOpen + 4;
		} else {
			--depth;
			if (depth == 0) {
				return block.mid(openEnd + 1, nextClose - (openEnd + 1));
			}
			pos = nextClose + 5;
		}
	}
	return QString();
}

[[nodiscard]] QStringList MapTokensToCategories(const QStringList &tokens) {
	QStringList cats;
	const auto addCat = [&](const QString &cat) {
		if (!cats.contains(cat)) {
			cats.push_back(cat);
		}
	};
	for (const auto &raw : tokens) {
		auto t = raw.trimmed().toLower();
		if (t.startsWith(u'#')) {
			t.remove(0, 1);
		}
		if (t.isEmpty()) {
			continue;
		}
		if (t.contains(u"chat"_q) || t.contains(u"чат"_q)
			|| t.contains(u"message"_q) || t.contains(u"сообщ"_q)) {
			addCat(u"Chats"_q);
		}
		if (t.contains(u"tool"_q) || t.contains(u"util"_q)
			|| t.contains(u"инструмент"_q) || t.contains(u"утилит"_q)) {
			addCat(u"Tools"_q);
		}
		if (t.contains(u"media"_q) || t.contains(u"медиа"_q)
			|| t.contains(u"audio"_q) || t.contains(u"video"_q)
			|| t.contains(u"music"_q) || t.contains(u"sticker"_q)
			|| t.contains(u"voice"_q) || t.contains(u"аудио"_q)
			|| t.contains(u"видео"_q) || t.contains(u"стикер"_q)) {
			addCat(u"Media"_q);
		}
		if (t.contains(u"appear"_q) || t.contains(u"design"_q)
			|| t.contains(u"theme"_q) || t.contains(u"ui"_q)
			|| t.contains(u"оформлен"_q) || t.contains(u"интерфейс"_q)
			|| t.contains(u"темы"_q) || t.contains(u"вид"_q)) {
			addCat(u"Appearance"_q);
		}
		if (t.contains(u"privac"_q) || t.contains(u"secur"_q)
			|| t.contains(u"ghost"_q) || t.contains(u"приват"_q)
			|| t.contains(u"безопас"_q) || t.contains(u"конфиденц"_q)) {
			addCat(u"Privacy"_q);
		}
		if (t.contains(u"integrat"_q) || t.contains(u"api"_q)
			|| t.contains(u"ai"_q) || t.contains(u"translate"_q)
			|| t.contains(u"интеграц"_q) || t.contains(u"сервис"_q)
			|| t.contains(u"нейросет"_q)) {
			addCat(u"Integrations"_q);
		}
		if (t.contains(u"fun"_q) || t.contains(u"game"_q)
			|| t.contains(u"entertain"_q) || t.contains(u"развлеч"_q)
			|| t.contains(u"фан"_q) || t.contains(u"юмор"_q)
			|| t.contains(u"игр"_q)) {
			addCat(u"Fun"_q);
		}
	}
	return cats;
}

struct MarketplacePluginEntry {
	int32 msgId = 0;
	QString filename;
	QString extension;
	QString sizeText;
	int64 sizeBytes = 0;
	QString version;
	QString pluginId;
	QString titleEn;
	QString titleRu;
	QString authorEn;
	QString authorRu;
	QString descEn;
	QString descRu;
	QString rawText;
	QStringList tags;
	QStringList categories;
	DocumentData *document = nullptr;
	bool fromWeb = false;
	bool fromMtproto = false;

	[[nodiscard]] QString displayTitle() const {
		const auto preferRu = (Spark::CurrentUiLang() == UiLang::Ru);
		const auto primary = preferRu ? titleRu : titleEn;
		const auto secondary = preferRu ? titleEn : titleRu;
		if (!primary.isEmpty()) {
			return primary;
		}
		if (!secondary.isEmpty()) {
			return secondary;
		}
		const auto base = QFileInfo(filename).completeBaseName();
		return base.isEmpty() ? filename : base;
	}

	[[nodiscard]] QString displayAuthor() const {
		const auto preferRu = (Spark::CurrentUiLang() == UiLang::Ru);
		const auto primary = preferRu ? authorRu : authorEn;
		const auto secondary = preferRu ? authorEn : authorRu;
		return !primary.isEmpty() ? primary : secondary;
	}

	[[nodiscard]] QString displayDescription() const {
		const auto preferRu = (Spark::CurrentUiLang() == UiLang::Ru);
		const auto primary = preferRu ? descRu : descEn;
		const auto secondary = preferRu ? descEn : descRu;
		if (!primary.isEmpty()) {
			return primary;
		}
		if (!secondary.isEmpty()) {
			return secondary;
		}
		return rawText;
	}
};

[[nodiscard]] const PluginMeta *FindInstalledPluginMatch(
		const MarketplacePluginEntry &entry,
		const QString &safeName,
		const QVector<PluginMeta> &installed) {
	const auto entryId = entry.pluginId.trimmed();
	const auto entryStem = NormalizePluginStem(safeName);
	const auto strippedEntryStem = StripVersionSuffixFromStem(entryStem);

	if (!entryId.isEmpty()) {
		for (const auto &meta : installed) {
			if (!meta.id.isEmpty()
				&& meta.id.compare(entryId, Qt::CaseInsensitive) == 0) {
				return &meta;
			}
		}
	}
	for (const auto &meta : installed) {
		if (QFileInfo(meta.filePath).fileName().compare(
				safeName, Qt::CaseInsensitive) == 0) {
			return &meta;
		}
	}
	if (!entryStem.isEmpty()) {
		for (const auto &meta : installed) {
			if (!meta.id.isEmpty()
				&& meta.id.compare(entryStem, Qt::CaseInsensitive) == 0) {
				return &meta;
			}
			const auto metaStem = NormalizePluginStem(meta.filePath);
			if (!metaStem.isEmpty() && metaStem == entryStem) {
				return &meta;
			}
		}
	}
	if (strippedEntryStem.size() >= 3) {
		for (const auto &meta : installed) {
			if (!meta.id.isEmpty()
				&& meta.id.compare(strippedEntryStem, Qt::CaseInsensitive) == 0) {
				return &meta;
			}
			const auto metaStripped = StripVersionSuffixFromStem(
				NormalizePluginStem(meta.filePath));
			if (!metaStripped.isEmpty() && metaStripped == strippedEntryStem) {
				return &meta;
			}
		}
	}
	return nullptr;
}

void ParseBilingualMarketplaceText(
		const QString &plainText,
		MarketplacePluginEntry &entry) {
	entry.rawText = plainText.trimmed();
	if (entry.rawText.isEmpty()) {
		return;
	}

	static const auto kHashtagRe = QRegularExpression(
		u"#([A-Za-z0-9_\\p{Cyrillic}]+)"_q);
	auto tagIt = kHashtagRe.globalMatch(entry.rawText);
	QStringList categoryTokens;
	while (tagIt.hasNext()) {
		const auto tag = u"#"_q + tagIt.next().captured(1);
		if (!entry.tags.contains(tag, Qt::CaseInsensitive)) {
			entry.tags.push_back(tag);
		}
		categoryTokens.push_back(tag);
	}

	enum class Section {
		None,
		Ru,
		En,
	};
	enum class ActiveField {
		None,
		Title,
		Author,
		Desc,
		Categories,
		Other,
	};

	auto section = Section::None;
	auto activeField = ActiveField::None;

	const auto lines = entry.rawText.split(u'\n');
	for (const auto &rawLine : lines) {
		auto line = rawLine.trimmed();
		if (line.isEmpty()) {
			if (activeField == ActiveField::Desc) {
				auto &target = (section == Section::Ru)
					? entry.descRu
					: entry.descEn;
				if (!target.isEmpty() && !target.endsWith(u'\n')) {
					target += u'\n';
				}
			}
			continue;
		}

		// Detect explicit [RU] / [EN] section markers.
		if (line.contains(u"[RU]"_q, Qt::CaseInsensitive)
			|| line.contains(u"🇷🇺"_q)
			|| line.compare(u"RU:"_q, Qt::CaseInsensitive) == 0) {
			section = Section::Ru;
			activeField = ActiveField::None;
			const auto idx = line.indexOf(u"RU"_q, 0, Qt::CaseInsensitive);
			if (idx >= 0) {
				const auto colon = line.indexOf(u':', idx);
				line = (colon >= 0) ? line.mid(colon + 1).trimmed() : QString();
			} else {
				line.clear();
			}
			if (line.isEmpty()) {
				continue;
			}
		} else if (line.contains(u"[EN]"_q, Qt::CaseInsensitive)
			|| line.contains(u"🇺🇸"_q)
			|| line.contains(u"🇬🇧"_q)
			|| line.compare(u"EN:"_q, Qt::CaseInsensitive) == 0) {
			section = Section::En;
			activeField = ActiveField::None;
			const auto idx = line.indexOf(u"EN"_q, 0, Qt::CaseInsensitive);
			if (idx >= 0) {
				const auto colon = line.indexOf(u':', idx);
				line = (colon >= 0) ? line.mid(colon + 1).trimmed() : QString();
			} else {
				line.clear();
			}
			if (line.isEmpty()) {
				continue;
			}
		}

		const auto matchPrefix = [&](std::initializer_list<const char *> keys, QString &outVal) {
			for (const auto *k : keys) {
				const auto prefix = QString::fromUtf8(k);
				if (line.startsWith(prefix, Qt::CaseInsensitive)) {
					outVal = line.mid(prefix.size()).trimmed();
					return true;
				}
			}
			return false;
		};

		QString val;
		if (matchPrefix({ "Название:" }, val)) {
			section = Section::Ru;
			entry.titleRu = val;
			activeField = ActiveField::Title;
		} else if (matchPrefix({ "Автор:" }, val)) {
			section = Section::Ru;
			entry.authorRu = val;
			activeField = ActiveField::Author;
		} else if (matchPrefix({ "Описание:" }, val)) {
			section = Section::Ru;
			entry.descRu = val;
			activeField = ActiveField::Desc;
		} else if (matchPrefix({ "Категории:", "Категория:" }, val)) {
			section = Section::Ru;
			activeField = ActiveField::Categories;
			for (const auto &tok : val.split(QRegularExpression(u"[,;/\\s]+"_q), Qt::SkipEmptyParts)) {
				categoryTokens.push_back(tok);
			}
		} else if (matchPrefix({ "Title:", "Name:" }, val)) {
			section = Section::En;
			entry.titleEn = val;
			activeField = ActiveField::Title;
		} else if (matchPrefix({ "Author:", "Developer:", "Dev:" }, val)) {
			section = Section::En;
			entry.authorEn = val;
			activeField = ActiveField::Author;
		} else if (matchPrefix({ "Description:", "Desc:" }, val)) {
			section = Section::En;
			entry.descEn = val;
			activeField = ActiveField::Desc;
		} else if (matchPrefix({ "Categories:", "Category:", "Tags:" }, val)) {
			section = Section::En;
			activeField = ActiveField::Categories;
			for (const auto &tok : val.split(QRegularExpression(u"[,;/\\s]+"_q), Qt::SkipEmptyParts)) {
				categoryTokens.push_back(tok);
			}
		} else if (matchPrefix({ "Версия:", "Version:", "Ver:" }, val)) {
			if (const auto ver = ExtractVersionToken(val); !ver.isEmpty()) {
				entry.version = ver;
			}
			activeField = ActiveField::Other;
		} else if (matchPrefix({ "ID:", "Plugin ID:", "Идентификатор:" }, val)) {
			auto cleanedId = val.section(QRegularExpression(u"\\s+"_q), 0, 0).trimmed();
			cleanedId.remove(u'`');
			if (!cleanedId.isEmpty()) {
				entry.pluginId = cleanedId;
			}
			activeField = ActiveField::Other;
		} else if (matchPrefix({ "Требования:", "Requirements:", "SDK:", "Min version:" }, val)) {
			activeField = ActiveField::Other;
		} else if (line.startsWith(u'#')) {
			activeField = ActiveField::Categories;
		} else if (activeField == ActiveField::Desc) {
			auto &target = (section == Section::Ru) ? entry.descRu : entry.descEn;
			if (!target.isEmpty() && !target.endsWith(u'\n')) {
				target += u'\n';
			}
			target += line;
		}
	}

	if (entry.version.isEmpty()) {
		static const auto kTitleVerRe = QRegularExpression(
			u"(?:^|\\s)v(\\d+(?:\\.\\d+)+(?:[-._][A-Za-z0-9.-]+)?)"_q,
			QRegularExpression::CaseInsensitiveOption);
		for (const auto &cand : { entry.titleEn, entry.titleRu }) {
			if (const auto m = kTitleVerRe.match(cand); m.hasMatch()) {
				entry.version = m.captured(1);
				break;
			}
		}
	}
	if (entry.version.isEmpty() && !entry.filename.isEmpty()) {
		static const auto kFileVerRe = QRegularExpression(
			u"[_-]?v?(\\d+(?:\\.\\d+)+)$"_q,
			QRegularExpression::CaseInsensitiveOption);
		const auto stem = QFileInfo(entry.filename).completeBaseName();
		if (const auto m = kFileVerRe.match(stem); m.hasMatch()) {
			entry.version = m.captured(1);
		}
	}

	entry.descRu = entry.descRu.trimmed();
	entry.descEn = entry.descEn.trimmed();
	entry.categories = MapTokensToCategories(categoryTokens);
}

struct WebCatalogPageResult {
	QVector<MarketplacePluginEntry> entries;
	int32 oldestMsgId = 0;
};

[[nodiscard]] WebCatalogPageResult ParseWebCatalogHtml(const QString &html) {
	WebCatalogPageResult parsed;
	static const auto kPostRe = QRegularExpression(
		u"data-post=\"exteraPluginsSup/(\\d+)\""_q,
		QRegularExpression::CaseInsensitiveOption);

	struct PostSpan {
		int32 msgId = 0;
		qsizetype pos = 0;
	};
	QVector<PostSpan> posts;
	auto postIt = kPostRe.globalMatch(html);
	while (postIt.hasNext()) {
		const auto m = postIt.next();
		bool ok = false;
		const auto id = m.captured(1).toInt(&ok);
		if (ok && id > 0) {
			posts.push_back({ id, m.capturedStart() });
			if (parsed.oldestMsgId == 0 || id < parsed.oldestMsgId) {
				parsed.oldestMsgId = id;
			}
		}
	}

	static const auto kDocTitleRe = QRegularExpression(
		u"class=\"tgme_widget_message_document_title[^\"]*\"[^>]*>(.*?)</div"_q,
		QRegularExpression::CaseInsensitiveOption | QRegularExpression::DotMatchesEverythingOption);
	static const auto kDocExtraRe = QRegularExpression(
		u"class=\"tgme_widget_message_document_extra[^\"]*\"[^>]*>(.*?)</div"_q,
		QRegularExpression::CaseInsensitiveOption | QRegularExpression::DotMatchesEverythingOption);

	for (qsizetype i = 0; i < posts.size(); ++i) {
		const auto startPos = posts[i].pos;
		const auto endPos = (i + 1 < posts.size())
			? posts[i + 1].pos
			: html.size();
		const auto block = html.mid(startPos, endPos - startPos);

		auto titleMatches = kDocTitleRe.globalMatch(block);
		QString chosenFilename;
		qsizetype chosenDocPos = -1;
		while (titleMatches.hasNext()) {
			const auto tm = titleMatches.next();
			const auto candidate = HtmlToPlainText(tm.captured(1)).trimmed();
			if (IsSupportedPluginExtension(candidate)) {
				chosenFilename = candidate;
				chosenDocPos = tm.capturedEnd();
				break;
			}
		}
		if (chosenFilename.isEmpty()) {
			continue;
		}

		MarketplacePluginEntry entry;
		entry.msgId = posts[i].msgId;
		entry.filename = SafePluginFilename(chosenFilename, entry.msgId);
		entry.extension = PluginExtensionBadge(entry.filename);
		entry.fromWeb = true;

		const auto extraMatch = kDocExtraRe.match(block, std::max<qsizetype>(0, chosenDocPos));
		if (extraMatch.hasMatch()) {
			entry.sizeText = HtmlToPlainText(extraMatch.captured(1)).trimmed();
		}

		const auto msgTextHtml = ExtractDivInnerHtml(
			block,
			u"tgme_widget_message_text"_q);
		if (!msgTextHtml.isEmpty()) {
			ParseBilingualMarketplaceText(HtmlToPlainText(msgTextHtml), entry);
		}

		parsed.entries.push_back(std::move(entry));
	}

	return parsed;
}

struct MarketplaceState {
	Main::Session *session = nullptr;
	base::weak_ptr<Main::Session> weakSession;
	ChannelData *channel = nullptr;
	bool resolvingChannel = false;
	std::vector<Fn<void(ChannelData *)>> resolveWaiters;

	QNetworkAccessManager *network = nullptr;
	::Ui::GenericBox *box = nullptr;
	::Ui::InputField *searchField = nullptr;
	::Ui::VerticalLayout *listLayout = nullptr;
	::Ui::SettingsButton *categoryButton = nullptr;
	rpl::variable<QString> statusText;
	rpl::variable<QString> categoryLabel;
	QString currentCategory = u"All"_q;

	std::map<int32, MarketplacePluginEntry, std::greater<int32>> entriesByMsgId;
	QVector<PluginMeta> installedPlugins;
	QSet<int32> downloadingMsgIds;
	int32 oldestMsgId = 0;
	bool loadingWeb = false;
	bool loadingMtproto = false;
	bool hasMore = true;
	Fn<void()> onPluginInstalled;

	Fn<void()> refreshInstalled;
	Fn<void()> rebuildList;
	Fn<void(int32)> fetchWebPage;
	Fn<void(int32)> fetchMtprotoHistory;
	Fn<void(MarketplacePluginEntry)> downloadAndInstall;
};

void MergeMarketplaceEntry(
		std::map<int32, MarketplacePluginEntry, std::greater<int32>> &map,
		MarketplacePluginEntry incoming) {
	auto it = map.find(incoming.msgId);
	if (it == map.end()) {
		map.emplace(incoming.msgId, std::move(incoming));
		return;
	}
	auto &existing = it->second;
	if (incoming.document) {
		existing.document = incoming.document;
	}
	if (incoming.sizeBytes > 0 && existing.sizeBytes <= 0) {
		existing.sizeBytes = incoming.sizeBytes;
	}
	if (!incoming.sizeText.isEmpty() && existing.sizeText.isEmpty()) {
		existing.sizeText = incoming.sizeText;
	}
	if (!incoming.filename.isEmpty() && existing.filename.isEmpty()) {
		existing.filename = incoming.filename;
		existing.extension = incoming.extension;
	}
	if (!incoming.version.isEmpty() && existing.version.isEmpty()) {
		existing.version = incoming.version;
	}
	if (!incoming.pluginId.isEmpty() && existing.pluginId.isEmpty()) {
		existing.pluginId = incoming.pluginId;
	}
	if (existing.rawText.isEmpty() && !incoming.rawText.isEmpty()) {
		existing.rawText = incoming.rawText;
		existing.titleEn = incoming.titleEn;
		existing.titleRu = incoming.titleRu;
		existing.authorEn = incoming.authorEn;
		existing.authorRu = incoming.authorRu;
		existing.descEn = incoming.descEn;
		existing.descRu = incoming.descRu;
		existing.tags = incoming.tags;
		existing.categories = incoming.categories;
		if (!incoming.version.isEmpty()) {
			existing.version = incoming.version;
		}
		if (!incoming.pluginId.isEmpty()) {
			existing.pluginId = incoming.pluginId;
		}
	} else {
		if (existing.titleEn.isEmpty()) existing.titleEn = incoming.titleEn;
		if (existing.titleRu.isEmpty()) existing.titleRu = incoming.titleRu;
		if (existing.authorEn.isEmpty()) existing.authorEn = incoming.authorEn;
		if (existing.authorRu.isEmpty()) existing.authorRu = incoming.authorRu;
		if (existing.descEn.isEmpty()) existing.descEn = incoming.descEn;
		if (existing.descRu.isEmpty()) existing.descRu = incoming.descRu;
		for (const auto &t : incoming.tags) {
			if (!existing.tags.contains(t, Qt::CaseInsensitive)) {
				existing.tags.push_back(t);
			}
		}
		for (const auto &c : incoming.categories) {
			if (!existing.categories.contains(c)) {
				existing.categories.push_back(c);
			}
		}
	}
	existing.fromWeb = existing.fromWeb || incoming.fromWeb;
	existing.fromMtproto = existing.fromMtproto || incoming.fromMtproto;
}

void ShowPluginMarketplaceBoxImpl(
		Window::SessionController *controller,
		QWidget *parent,
		Fn<void()> onPluginInstalled) {
	if (SparkSettings::streamerMode()) {
		return;
	}
	controller = ResolveSessionController(controller, parent);
	Main::Session * const session = ResolveActiveSession(controller);

	auto box = Box([=](not_null<::Ui::GenericBox*> box) {
		box->setTitle(Spark::TrValue(
			"Plugin Marketplace (@exteraPluginsSup)",
			"Магазин плагинов (@exteraPluginsSup)",
			"Plugin-Store (@exteraPluginsSup)"));
		box->setWidth(st::boxWideWidth);
		box->setMaxHeight(st::boxMaxListHeight);

		box->addButton(
			Spark::TrValue("Close", "Закрыть", "Schließen"),
			[=] { box->closeBox(); });

		const auto state = box->lifetime().make_state<MarketplaceState>();
		state->box = box.get();
		state->session = session;
		state->weakSession = session ? base::make_weak(session) : base::weak_ptr<Main::Session>{};
		state->network = new QNetworkAccessManager(box.get());
		state->onPluginInstalled = std::move(onPluginInstalled);
		state->categoryLabel = MarketplaceCategoryLabel(state->currentCategory);
		state->statusText = Spark::Tr(
			"Loading catalog from @exteraPluginsSup…",
			"Загрузка каталога из @exteraPluginsSup…",
			"Katalog von @exteraPluginsSup wird geladen…");

		const auto weakBox = base::make_weak(box.get());

		const auto layout = box->verticalLayout();
		::Ui::AddSkip(layout);

		state->searchField = box->addRow(
			object_ptr<::Ui::InputField>(
				box,
				st::defaultInputField,
				::Ui::InputField::Mode::SingleLine,
				Spark::TrValue(
					"Search plugins by name, author, tag…",
					"Поиск по названию, автору, тегу…",
					"Plugins nach Name, Autor, Tag suchen…")),
			st::boxRowPadding);
		box->setFocusCallback([=] {
			if (state->searchField) {
				state->searchField->setFocusFast();
			}
		});

		::Ui::AddSkip(layout);
		state->categoryButton = ::Settings::AddButtonWithLabel(
			layout,
			Spark::TrValue(
				"Category",
				"Категория",
				"Kategorie"),
			state->categoryLabel.value(),
			st::settingsButton,
			{ &st::menuIconSelect });

		layout->add(
			object_ptr<::Ui::FlatLabel>(
				layout,
				state->statusText.value(),
				st::settingsExperimentalAbout),
			st::settingsExperimentalAboutPadding);

		::Ui::AddDivider(layout);
		state->listLayout = layout->add(object_ptr<::Ui::VerticalLayout>(layout));
		::Ui::AddSkip(layout);

		box->lifetime().add([state] {
			state->refreshInstalled = nullptr;
			state->rebuildList = nullptr;
			state->fetchWebPage = nullptr;
			state->fetchMtprotoHistory = nullptr;
			state->downloadAndInstall = nullptr;
			state->onPluginInstalled = nullptr;
			state->resolveWaiters.clear();
		});

		state->refreshInstalled = [=] {
			if (!SparkSettings::pluginsEnabled()) {
				return;
			}
			const auto discoverNow = [weakBox, state] {
				Plugins::PythonEngine::instance().requestDiscover(
					[weakBox, state](QVector<PluginMeta> discovered) {
						if (!weakBox) {
							return;
						}
						state->installedPlugins = std::move(discovered);
						if (state->rebuildList) {
							state->rebuildList();
						}
					});
			};
			if (Plugins::PythonEngine::instance().running()) {
				discoverNow();
			} else {
				Plugins::PythonEngine::instance().requestStart(
					[weakBox, discoverNow](bool ok) {
						if (weakBox && ok) {
							discoverNow();
						}
					});
			}
		};

		const auto resolveChannel = [=](Fn<void(ChannelData *)> done) {
			if (!state->weakSession || !state->session) {
				done(nullptr);
				return;
			}
			if (state->channel) {
				done(state->channel);
				return;
			}
			if (const auto peer = state->session->data().peerByUsername(
					u"exteraPluginsSup"_q)) {
				if (const auto ch = peer->asChannel()) {
					state->channel = ch;
					done(ch);
					return;
				}
			}
			state->resolveWaiters.push_back(std::move(done));
			if (state->resolvingChannel) {
				return;
			}
			state->resolvingChannel = true;
			state->session->api().request(MTPcontacts_ResolveUsername(
				MTP_flags(0),
				MTP_string(kMarketplaceChannelUsername),
				MTP_string()
			)).done([=](const MTPcontacts_ResolvedPeer &result) {
				if (!weakBox) {
					return;
				}
				state->resolvingChannel = false;
				ChannelData *resolved = nullptr;
				if (state->weakSession && state->session) {
					result.match([&](const MTPDcontacts_resolvedPeer &data) {
						state->session->data().processUsers(data.vusers());
						state->session->data().processChats(data.vchats());
						if (const auto peerId = peerFromMTP(data.vpeer())) {
							if (const auto ch = state->session->data().peer(peerId)->asChannel()) {
								resolved = ch;
							}
						}
					});
				}
				state->channel = resolved;
				auto waiters = std::move(state->resolveWaiters);
				state->resolveWaiters.clear();
				for (auto &w : waiters) {
					if (w) {
						w(resolved);
					}
				}
			}).fail([=](const MTP::Error &) {
				if (!weakBox) {
					return;
				}
				state->resolvingChannel = false;
				auto waiters = std::move(state->resolveWaiters);
				state->resolveWaiters.clear();
				for (auto &w : waiters) {
					if (w) {
						w(nullptr);
					}
				}
			}).send();
		};

		const auto updateStatusSummary = [=](int shownCount, int updatesCount) {
			const auto total = int(state->entriesByMsgId.size());
			if (state->loadingWeb && total == 0) {
				state->statusText = Spark::Tr(
					"Fetching @exteraPluginsSup catalog…",
					"Загрузка каталога @exteraPluginsSup…",
					"@exteraPluginsSup-Katalog wird geladen…");
				return;
			}
			if (total == 0) {
				state->statusText = Spark::Tr(
					"No plugins loaded yet.",
					"Плагины ещё не загружены.",
					"Noch keine Plugins geladen.");
				return;
			}
			const auto updateSuffix = (updatesCount > 0)
				? Spark::Tr(
					" · %1 update(s) available",
					" · доступно обновлений: %1",
					" · %1 Update(s) verfügbar").arg(updatesCount)
				: QString();
			if (state->loadingWeb || state->loadingMtproto) {
				state->statusText = Spark::Tr(
					"Showing %1 of %2 plugins · Syncing…",
					"Показано %1 из %2 плагинов · Синхронизация…",
					"%1 von %2 Plugins angezeigt · Synchronisierung…")
					.arg(shownCount)
					.arg(total) + updateSuffix;
			} else {
				state->statusText = Spark::Tr(
					"Showing %1 of %2 plugins from @exteraPluginsSup",
					"Показано %1 из %2 плагинов из @exteraPluginsSup",
					"%1 von %2 Plugins aus @exteraPluginsSup angezeigt")
					.arg(shownCount)
					.arg(total) + updateSuffix;
			}
		};

		state->downloadAndInstall = [=](MarketplacePluginEntry entry) {
			if (!state->weakSession || !state->session) {
				box->showToast(Spark::Tr(
					"Please sign in to your Telegram account to download plugin files from @exteraPluginsSup.",
					"Войдите в аккаунт Telegram, чтобы скачивать файлы плагинов из @exteraPluginsSup.",
					"Bitte melde dich bei deinem Telegram-Konto an, um Plugin-Dateien von @exteraPluginsSup herunterzuladen."));
				return;
			}
			if (state->downloadingMsgIds.contains(entry.msgId)) {
				return;
			}
			const auto safeName = SafePluginFilename(entry.filename, entry.msgId);
			const auto *existingInstalled = FindInstalledPluginMatch(
				entry,
				safeName,
				state->installedPlugins);
			const auto existingFilePath = existingInstalled
				? existingInstalled->filePath
				: QString();
			const auto existingId = existingInstalled
				? existingInstalled->id
				: QString();
			const auto existingVersion = existingInstalled
				? existingInstalled->version.trimmed()
				: QString();
			const auto isUpdate = (existingInstalled != nullptr)
				&& !existingVersion.isEmpty()
				&& !entry.version.trimmed().isEmpty()
				&& (ComparePluginVersions(existingVersion, entry.version.trimmed()) < 0);

			state->downloadingMsgIds.insert(entry.msgId);
			box->showToast(Spark::Tr(
				"Downloading %1…",
				"Загрузка %1…",
				"%1 wird heruntergeladen…").arg(safeName));
			state->statusText = Spark::Tr(
				"Downloading %1…",
				"Загрузка %1…",
				"%1 wird heruntergeladen…").arg(safeName);
			if (state->rebuildList) {
				state->rebuildList();
			}

			const auto finishFailure = [=](const QString &errMsg) {
				if (!weakBox) {
					return;
				}
				state->downloadingMsgIds.remove(entry.msgId);
				state->statusText = errMsg;
				box->showToast(errMsg);
				if (state->rebuildList) {
					state->rebuildList();
				}
			};

			const auto startDocumentDownload = [=](
					not_null<ChannelData*> channel,
					not_null<DocumentData*> doc) {
				const auto finalName = SafePluginFilename(
					IsSupportedPluginExtension(doc->filename())
						? doc->filename()
						: safeName,
					entry.msgId);
				const auto pluginsDir = SparkSettings::pluginsDir();
				QDir().mkpath(pluginsDir);
				const auto targetFilePath = QDir(pluginsDir).filePath(finalName);
				if (QFile::exists(targetFilePath)) {
					QFile::remove(targetFilePath);
				}

				const auto mediaView = doc->createMediaView();
				const auto completedFlag = std::make_shared<bool>(false);
				const auto dlLifetime = std::make_shared<rpl::lifetime>();

				const auto handleComplete = [=] {
					if (*completedFlag || !weakBox) {
						return;
					}
					const auto fileReady = QFileInfo::exists(targetFilePath)
						&& QFileInfo(targetFilePath).size() > 0;
					if (!fileReady && mediaView && mediaView->loaded(true) && !mediaView->bytes().isEmpty()) {
						QFile out(targetFilePath);
						if (out.open(QIODevice::WriteOnly)) {
							out.write(mediaView->bytes());
							out.flush();
							out.close();
						}
					}
					const auto existsNow = QFileInfo::exists(targetFilePath)
						&& QFileInfo(targetFilePath).size() > 0;
					if (doc->loading() && !existsNow) {
						return;
					}
					*completedFlag = true;
					dlLifetime->destroy();
					state->downloadingMsgIds.remove(entry.msgId);

					if (!existsNow || doc->status == FileDownloadFailed) {
						finishFailure(Spark::Tr(
							"Failed to download %1 from Telegram.",
							"Не удалось скачать %1 из Telegram.",
							"%1 konnte nicht von Telegram heruntergeladen werden.")
							.arg(finalName));
						return;
					}

					if (state->rebuildList) {
						state->rebuildList();
					}
					box->showToast(Spark::Tr(
						"Downloaded %1. Inspecting plugin…",
						"Скачан %1. Проверка плагина…",
						"%1 heruntergeladen. Plugin wird geprüft…").arg(finalName));

					const auto proceedDiscover = [=] {
						crl::async([
								weakBox,
								targetFilePath,
								finalName,
								existingFilePath,
								existingId,
								isUpdate,
								pluginsDir,
								state] {
							const auto classified = Plugins::PythonEngine::instance()
								.classify(targetFilePath);

							// If updating replaced an older version with a different filename
							// for the exact same plugin id inside pluginsDir, remove the duplicate.
							if (!existingFilePath.isEmpty()
								&& !existingId.isEmpty()
								&& !classified.id.isEmpty()
								&& classified.id == existingId) {
								const auto targetCanon = QDir::cleanPath(
									QFileInfo(targetFilePath).canonicalFilePath());
								const auto oldCanon = QDir::cleanPath(
									QFileInfo(existingFilePath).canonicalFilePath());
								const auto rootCanon = QDir::cleanPath(
									QDir(pluginsDir).canonicalPath());
								const auto rootPrefix = rootCanon.endsWith(u'/')
									? rootCanon
									: (rootCanon + u'/');
								if (!oldCanon.isEmpty()
									&& oldCanon.compare(targetCanon, Qt::CaseInsensitive) != 0
									&& oldCanon.startsWith(rootPrefix, Qt::CaseInsensitive)) {
									QFile::remove(oldCanon);
								}
							}

							auto discovered = Plugins::PythonEngine::instance().discoverPlugins();
							std::optional<PluginMeta> matched;
							const auto targetCanonical = QFileInfo(targetFilePath).canonicalFilePath();
							for (const auto &m : discovered) {
								if (QFileInfo(m.filePath).canonicalFilePath() == targetCanonical
									|| QFileInfo(m.filePath).fileName() == finalName) {
									matched = m;
									break;
								}
							}
							if (!matched) {
								matched = classified;
							}
							crl::on_main(weakBox, [
									weakBox,
									discovered = std::move(discovered),
									meta = *matched,
									finalName,
									isUpdate,
									state] {
								if (!weakBox) {
									return;
								}
								state->installedPlugins = discovered;
								if (state->onPluginInstalled) {
									state->onPluginInstalled();
								}
								if (state->rebuildList) {
									state->rebuildList();
								}
								if (!meta.enabled()) {
									const auto reason = meta.rejectionReason.isEmpty()
										? Spark::Tr(
											"This file format or plugin cannot be activated on Spark Desktop.",
											"Этот формат файла или плагин нельзя активировать в Spark Desktop.",
											"Dieses Dateiformat oder Plugin kann in Spark Desktop nicht aktiviert werden.")
										: meta.rejectionReason;
									weakBox->getDelegate()->show(::Ui::MakeInformBox(
										Spark::Tr(
											"Saved \"%1\" to your plugins folder.\n\n%2",
											"Файл «%1» сохранён в папку плагинов.\n\n%2",
											"„%1“ im Plugin-Ordner gespeichert.\n\n%2")
											.arg(finalName, reason)));
									return;
								}
								if (!state->weakSession || !state->session) {
									return;
								}
								const auto accountId = static_cast<AccountId>(
									state->session->userId().bare);
								const auto isLoadedNow = Plugins::PythonEngine::instance()
									.isPluginLoaded(accountId, meta.id);

								if (isLoadedNow) {
									weakBox->getDelegate()->show(::Ui::MakeConfirmBox({
										.text = Spark::Tr(
											"Updated \"%1\" to v%2.\n\n"
											"Reload this plugin now to apply the new version?",
											"Плагин «%1» обновлён до v%2.\n\n"
											"Перезагрузить его сейчас, чтобы применить новую версию?",
											"„%1“ auf v%2 aktualisiert.\n\n"
											"Dieses Plugin jetzt neu laden, um die neue Version anzuwenden?")
											.arg(meta.name, meta.version),
										.confirmed = crl::guard(weakBox.get(), [=](Fn<void()> close) {
											close();
											const auto doReload = crl::guard(weakBox.get(), [=] {
												state->statusText = Spark::Tr(
													"Reloading %1…",
													"Перезагрузка %1…",
													"%1 wird neu geladen…").arg(meta.name);
												Plugins::PythonEngine::instance().requestReload(
													meta,
													accountId,
													[weakBox, name = meta.name, ver = meta.version, state](bool ok) {
														if (!weakBox) {
															return;
														}
														const auto msg = ok
															? Spark::Tr(
																"Reloaded %1 (v%2).",
																"Плагин %1 (v%2) перезагружен.",
																"%1 (v%2) neu geladen.").arg(name, ver)
															: Spark::Tr(
																"Failed to reload %1. Check plugin logs.",
																"Не удалось перезагрузить %1. Проверьте логи плагина.",
																"Neuladen von %1 fehlgeschlagen. Plugin-Logs prüfen.")
																.arg(name);
														state->statusText = msg;
														weakBox->showToast(msg);
														if (state->refreshInstalled) {
															state->refreshInstalled();
														}
														if (state->onPluginInstalled) {
															state->onPluginInstalled();
														}
													});
											});
											if (!meta.requirements.isEmpty()) {
												state->statusText = Spark::Tr(
													"Installing requirements for %1…",
													"Установка зависимостей для %1…",
													"Abhängigkeiten für %1 werden installiert…")
													.arg(meta.name);
												const auto metaCopy = meta;
												crl::async([weakBox, metaCopy, doReload, state] {
													const auto reqOk = Plugins::PythonEngine::instance()
														.installRequirements(metaCopy);
													crl::on_main(weakBox, [weakBox, reqOk, name = metaCopy.name, doReload, state] {
														if (!reqOk) {
															const auto errMsg = Spark::Tr(
																"Failed to install pip requirements for %1.",
																"Не удалось установить pip-зависимости для %1.",
																"Installation der pip-Abhängigkeiten für %1 fehlgeschlagen.")
																.arg(name);
															state->statusText = errMsg;
															weakBox->showToast(errMsg);
															return;
														}
														doReload();
													});
												});
											} else {
												doReload();
											}
										}),
										.confirmText = Spark::Tr(
											"Reload Now",
											"Перезагрузить",
											"Jetzt neu laden"),
										.cancelText = Spark::Tr(
											"Later",
											"Позже",
											"Später"),
										.title = Spark::Tr(
											"Plugin Updated",
											"Плагин обновлён",
											"Plugin aktualisiert"),
									}));
									return;
								}

								if (isUpdate) {
									weakBox->showToast(Spark::Tr(
										"Updated %1 to v%2.",
										"Плагин %1 обновлён до v%2.",
										"%1 auf v%2 aktualisiert.")
										.arg(meta.name, meta.version));
								}

								PromptTrustAndEnablePlugin(
									weakBox.get(),
									meta,
									accountId,
									[state](const QString &msg) {
										state->statusText = msg;
									},
									[state](bool) {
										if (state->refreshInstalled) {
											state->refreshInstalled();
										}
										if (state->onPluginInstalled) {
											state->onPluginInstalled();
										}
										if (state->rebuildList) {
											state->rebuildList();
										}
									});
							});
						});
					};

					if (!Plugins::PythonEngine::instance().running()) {
						Plugins::PythonEngine::instance().requestStart([weakBox, proceedDiscover](bool ok) {
							if (!weakBox) {
								return;
							}
							if (ok) {
								proceedDiscover();
							} else {
								weakBox->showToast(Spark::Tr(
									"Saved plugin file, but portable Python runtime is unavailable.",
									"Файл плагина сохранён, но портативная среда Python недоступна.",
									"Plugin-Datei gespeichert, aber portables Python ist nicht verfügbar."));
							}
						});
					} else {
						proceedDiscover();
					}
				};

				doc->save(
					FullMsgId(channel->id, MsgId(entry.msgId)),
					targetFilePath);

				if (!doc->loading()) {
					handleComplete();
					return;
				}

				if (state->weakSession && state->session) {
					state->session->downloaderTaskFinished(
					) | rpl::on_next([=] {
						handleComplete();
					}, *dlLifetime);
					// Also keep dlLifetime tied to box lifetime so it cancels on box close.
					box->lifetime().add([dlLifetime] {
						dlLifetime->destroy();
					});
				}
			};

			resolveChannel([=](ChannelData *channel) {
				if (!weakBox) {
					return;
				}
				if (!channel || !state->weakSession || !state->session) {
					finishFailure(Spark::Tr(
						"Could not resolve @exteraPluginsSup channel.",
						"Не удалось найти канал @exteraPluginsSup.",
						"Kanal @exteraPluginsSup konnte nicht aufgelöst werden."));
					return;
				}
				state->session->api().request(MTPchannels_GetMessages(
					channel->inputChannel(),
					MTP_vector<MTPInputMessage>(
						1,
						MTP_inputMessageID(MTP_int(entry.msgId)))
				)).done([=](const MTPmessages_Messages &result) {
					if (!weakBox) {
						return;
					}
					if (!state->weakSession || !state->session) {
						finishFailure(Spark::Tr(
							"Session detached during download.",
							"Сессия была завершена во время загрузки.",
							"Sitzung während des Downloads getrennt."));
						return;
					}
					DocumentData *foundDoc = nullptr;
					result.match([&](const MTPDmessages_messagesNotModified &) {
					}, [&](const auto &data) {
						state->session->data().processUsers(data.vusers());
						state->session->data().processChats(data.vchats());
						for (const auto &msg : data.vmessages().v) {
							msg.match([&](const MTPDmessage &m) {
								if (int32(m.vid().v) != entry.msgId) {
									return;
								}
								if (const auto media = m.vmedia()) {
									media->match([&](const MTPDmessageMediaDocument &dm) {
										if (const auto docTl = dm.vdocument()) {
											foundDoc = state->session->data().processDocument(
												*docTl,
												dm.valt_documents()).get();
										}
									}, [](const auto &) {});
								}
							}, [](const auto &) {});
						}
					});
					if (!foundDoc) {
						foundDoc = entry.document;
					}
					if (!foundDoc) {
						finishFailure(Spark::Tr(
							"Plugin file not found in @exteraPluginsSup message #%1.",
							"Файл плагина не найден в сообщении #%1 канала @exteraPluginsSup.",
							"Plugin-Datei in @exteraPluginsSup-Nachricht #%1 nicht gefunden.")
							.arg(entry.msgId));
						return;
					}
					startDocumentDownload(channel, foundDoc);
				}).fail([=](const MTP::Error &) {
					finishFailure(Spark::Tr(
						"Failed to fetch message #%1 from @exteraPluginsSup.",
						"Не удалось получить сообщение #%1 из @exteraPluginsSup.",
						"Nachricht #%1 von @exteraPluginsSup konnte nicht abgerufen werden.")
						.arg(entry.msgId));
				}).send();
			});
		};

		state->rebuildList = [=] {
			if (!state->listLayout) {
				return;
			}
			state->listLayout->clear();

			const auto query = state->searchField
				? state->searchField->getLastText().trimmed().toLower()
				: QString();
			const auto pluginsDir = SparkSettings::pluginsDir();

			std::vector<MarketplacePluginEntry> filtered;
			filtered.reserve(state->entriesByMsgId.size());
			for (const auto &[id, entry] : state->entriesByMsgId) {
				Q_UNUSED(id);
				if (state->currentCategory != u"All"_q
					&& !entry.categories.contains(state->currentCategory)) {
					continue;
				}
				if (!query.isEmpty()) {
					const auto haystack = (
						entry.displayTitle() + u'\n'
						+ entry.titleEn + u'\n'
						+ entry.titleRu + u'\n'
						+ entry.authorEn + u'\n'
						+ entry.authorRu + u'\n'
						+ entry.filename + u'\n'
						+ entry.descEn + u'\n'
						+ entry.descRu + u'\n'
						+ entry.tags.join(u' ')
					).toLower();
					if (!haystack.contains(query)) {
						continue;
					}
				}
				filtered.push_back(entry);
			}

			const auto findInstalled = [&](const MarketplacePluginEntry &entry, const QString &safeName) -> const PluginMeta * {
				const auto targetStem = QFileInfo(safeName).completeBaseName().toLower();
				for (const auto &meta : state->installedPlugins) {
					if (!entry.pluginId.isEmpty()
						&& meta.id.compare(entry.pluginId, Qt::CaseInsensitive) == 0) {
						return &meta;
					}
					if (!meta.filePath.isEmpty()) {
						const auto instName = QFileInfo(meta.filePath).fileName();
						if (instName.compare(safeName, Qt::CaseInsensitive) == 0
							|| QFileInfo(instName).completeBaseName().compare(targetStem, Qt::CaseInsensitive) == 0) {
							return &meta;
						}
					}
				}
				return nullptr;
			};

			int updatesCount = 0;
			for (const auto &entry : filtered) {
				const auto safeName = SafePluginFilename(entry.filename, entry.msgId);
				if (const auto *inst = findInstalled(entry, safeName)) {
					if (!entry.version.isEmpty()
						&& !inst->version.isEmpty()
						&& ComparePluginVersions(inst->version, entry.version) < 0) {
						++updatesCount;
					}
				}
			}

			updateStatusSummary(int(filtered.size()), updatesCount);

			if (filtered.empty()) {
				const auto emptyText = (state->loadingWeb && state->entriesByMsgId.empty())
					? Spark::Tr(
						"Loading plugins from @exteraPluginsSup…",
						"Загрузка плагинов из @exteraPluginsSup…",
						"Plugins von @exteraPluginsSup werden geladen…")
					: Spark::Tr(
						"No matching plugins found.",
						"Подходящие плагины не найдены.",
						"Keine passenden Plugins gefunden.");
				state->listLayout->add(
					object_ptr<::Ui::FlatLabel>(
						state->listLayout,
						emptyText,
						st::settingsSearchNoResults),
					st::settingsSearchNoResultsPadding);
			} else {
				for (const auto &entry : filtered) {
					const auto safeName = SafePluginFilename(entry.filename, entry.msgId);
					const auto *instMeta = findInstalled(entry, safeName);
					const auto isInstalled = (instMeta != nullptr)
						|| QFileInfo::exists(QDir(pluginsDir).filePath(safeName));
					const auto installedVersion = instMeta ? instMeta->version : QString();
					const auto hasUpdate = isInstalled
						&& !installedVersion.isEmpty()
						&& !entry.version.isEmpty()
						&& ComparePluginVersions(installedVersion, entry.version) < 0;
					const auto isDownloading = state->downloadingMsgIds.contains(entry.msgId);

					auto headerTitle = u"%1  [%2]"_q.arg(
						entry.displayTitle(),
						entry.extension);
					if (!entry.version.isEmpty()) {
						headerTitle += u" · v%1"_q.arg(entry.version);
					}
					const auto author = entry.displayAuthor();
					auto metaLine = safeName;
					if (!author.isEmpty()) {
						metaLine += Spark::Tr(
							" · by %1",
							" · автор: %1",
							" · von %1").arg(author);
					}
					if (!entry.sizeText.isEmpty()) {
						metaLine += u" · %1"_q.arg(entry.sizeText);
					}
					if (hasUpdate) {
						metaLine += u" · "_q + Spark::Tr(
							"Update available (v%1 -> v%2)",
							"Доступно обновление (v%1 -> v%2)",
							"Update verfügbar (v%1 -> v%2)")
							.arg(installedVersion, entry.version);
					} else if (isInstalled) {
						metaLine += u" · "_q + (installedVersion.isEmpty()
							? Spark::Tr(
								"Installed ✓",
								"Установлен ✓",
								"Installiert ✓")
							: Spark::Tr(
								"Installed (v%1) ✓",
								"Установлен (v%1) ✓",
								"Installiert (v%1) ✓").arg(installedVersion));
					}

					const auto titleLabel = state->listLayout->add(
						object_ptr<::Ui::FlatLabel>(
							state->listLayout,
							headerTitle,
							st::settingsExperimentalTitle),
						st::settingsExperimentalTitlePadding);
					titleLabel->setSelectable(true);

					auto descBody = metaLine;
					const auto desc = entry.displayDescription().trimmed();
					if (!desc.isEmpty()) {
						descBody += u"\n%1"_q.arg(desc);
					}
					if (!entry.tags.isEmpty()) {
						descBody += u"\n%1"_q.arg(entry.tags.join(u" "_q));
					}
					const auto descLabel = state->listLayout->add(
						object_ptr<::Ui::FlatLabel>(
							state->listLayout,
							descBody,
							st::boxDividerLabel),
						st::boxRowPadding);
					descLabel->setSelectable(true);

					const auto actionText = isDownloading
						? Spark::Tr(
							"Downloading…",
							"Загрузка…",
							"Wird heruntergeladen…")
						: hasUpdate
						? Spark::Tr(
							"Update to v%1",
							"Обновить до v%1",
							"Auf v%1 aktualisieren").arg(entry.version)
						: isInstalled
						? (installedVersion.isEmpty()
							? Spark::Tr(
								"Installed ✓",
								"Установлен ✓",
								"Installiert ✓")
							: Spark::Tr(
								"Installed (v%1) ✓",
								"Установлен (v%1) ✓",
								"Installiert (v%1) ✓").arg(installedVersion))
						: Spark::Tr(
							"Download & Install",
							"Скачать и установить",
							"Herunterladen & installieren");
					const auto rightText = isDownloading
						? safeName
						: hasUpdate
						? Spark::Tr("Update", "Обновить", "Aktualisieren")
						: isInstalled
						? Spark::Tr("Reinstall", "Переустановить", "Neu installieren")
						: entry.sizeText;

					const auto actionBtn = ::Settings::AddButtonWithLabel(
						state->listLayout,
						rpl::single(actionText),
						rpl::single(rightText),
						(isInstalled && !hasUpdate) ? st::settingsButton : st::settingsButtonLight,
						{ (isInstalled && !hasUpdate) ? &st::menuIconMarkRead : &st::menuIconDownload });
					actionBtn->setClickedCallback([=] {
						crl::on_main(weakBox, [state, entry] {
							if (state->downloadAndInstall) {
								state->downloadAndInstall(entry);
							}
						});
					});

					actionBtn->events(
					) | rpl::on_next([=](not_null<QEvent*> e) {
						if (e->type() != QEvent::ContextMenu) {
							return;
						}
						const auto ce = static_cast<QContextMenuEvent*>(e.get());
						e->accept();
						const auto menu = new ::Ui::PopupMenu(
							box.get(),
							st::popupMenuWithIcons);
						menu->deleteOnHide(true);
						menu->addAction(
							isInstalled
								? Spark::Tr("Reinstall Plugin", "Переустановить плагин", "Plugin neu installieren")
								: Spark::Tr("Download & Install", "Скачать и установить", "Herunterladen & installieren"),
							[=] {
								if (state->downloadAndInstall) {
									state->downloadAndInstall(entry);
								}
							},
							&st::menuIconDownload);
						menu->addAction(
							Spark::Tr("Copy Post Link", "Копировать ссылку на пост", "Beitragslink kopieren"),
							[=] {
								const auto link = u"https://t.me/exteraPluginsSup/%1"_q.arg(entry.msgId);
								QGuiApplication::clipboard()->setText(link);
								box->showToast(Spark::Tr(
									"Post link copied.",
									"Ссылка на пост скопирована.",
									"Beitragslink kopiert."));
							},
							&st::menuIconCopy);
						menu->popup(::Ui::PopupMenu::ConstrainToParentScreen(
							menu,
							ce->globalPos()));
					}, actionBtn->lifetime());

					::Ui::AddDivider(state->listLayout);
				}
			}

			if (state->hasMore) {
				::Ui::AddSkip(state->listLayout);
				const auto loadMoreBtn = ::Settings::AddButtonWithIcon(
					state->listLayout,
					state->loadingWeb
						? Spark::TrValue(
							"Loading more plugins…",
							"Загрузка плагинов…",
							"Weitere Plugins werden geladen…")
						: Spark::TrValue(
							"Load More Plugins",
							"Загрузить ещё плагины",
							"Weitere Plugins laden"),
					st::settingsButtonLight,
					{ &st::menuIconRestore });
				loadMoreBtn->setClickedCallback([=] {
					crl::on_main(weakBox, [state] {
						if (state->loadingWeb || state->oldestMsgId <= 1) {
							return;
						}
						if (state->fetchWebPage) {
							state->fetchWebPage(state->oldestMsgId);
						}
						if (state->fetchMtprotoHistory) {
							state->fetchMtprotoHistory(state->oldestMsgId);
						}
					});
				});
			}

			if (state->listLayout->width() > 0) {
				state->listLayout->resizeToWidth(state->listLayout->width());
			}
		};

		state->fetchWebPage = [=](int32 beforeMsgId) {
			if (state->loadingWeb) {
				return;
			}
			state->loadingWeb = true;
			if (state->rebuildList) {
				state->rebuildList();
			}

			const auto urlString = (beforeMsgId > 0)
				? u"https://t.me/s/exteraPluginsSup?before=%1"_q.arg(beforeMsgId)
				: u"https://t.me/s/exteraPluginsSup"_q;
			auto request = QNetworkRequest(QUrl(urlString));
			request.setHeader(
				QNetworkRequest::UserAgentHeader,
				u"Mozilla/5.0 (Windows NT 10.0; Win64; x64) SparkDesktop/7.4"_q);
			const auto reply = state->network->get(request);
			QObject::connect(reply, &QNetworkReply::finished, box.get(), [=] {
				const auto err = reply->error();
				const auto body = (err == QNetworkReply::NoError)
					? QString::fromUtf8(reply->readAll())
					: QString();
				reply->deleteLater();
				if (!weakBox) {
					return;
				}
				state->loadingWeb = false;
				if (err != QNetworkReply::NoError || body.isEmpty()) {
					if (state->entriesByMsgId.empty()) {
						state->statusText = Spark::Tr(
							"Could not reach https://t.me/s/exteraPluginsSup.",
							"Не удалось загрузить https://t.me/s/exteraPluginsSup.",
							"https://t.me/s/exteraPluginsSup konnte nicht erreicht werden.");
					}
					if (state->rebuildList) {
						state->rebuildList();
					}
					return;
				}

				const auto page = ParseWebCatalogHtml(body);
				const auto prevOldest = state->oldestMsgId;
				if (page.oldestMsgId > 0
					&& (state->oldestMsgId == 0 || page.oldestMsgId < state->oldestMsgId)) {
					state->oldestMsgId = page.oldestMsgId;
				} else if (beforeMsgId > 0) {
					state->hasMore = false;
				}
				if (state->oldestMsgId <= 1) {
					state->hasMore = false;
				}
				if (beforeMsgId > 0 && state->oldestMsgId == prevOldest) {
					state->hasMore = false;
				}
				for (const auto &entry : page.entries) {
					MergeMarketplaceEntry(state->entriesByMsgId, entry);
				}
				if (state->rebuildList) {
					state->rebuildList();
				}
			});
		};

		state->fetchMtprotoHistory = [=](int32 offsetId) {
			if (!state->weakSession || !state->session || state->loadingMtproto) {
				return;
			}
			state->loadingMtproto = true;
			resolveChannel([=](ChannelData *channel) {
				if (!weakBox) {
					return;
				}
				if (!channel || !state->weakSession || !state->session) {
					state->loadingMtproto = false;
					if (state->rebuildList) {
						state->rebuildList();
					}
					return;
				}
				state->session->api().request(MTPmessages_GetHistory(
					channel->input(),
					MTP_int(offsetId),
					MTP_int(0),
					MTP_int(0),
					MTP_int(50),
					MTP_int(0),
					MTP_int(0),
					MTP_long(0)
				)).done([=](const MTPmessages_Messages &result) {
					if (!weakBox) {
						return;
					}
					state->loadingMtproto = false;
					if (!state->weakSession || !state->session) {
						if (state->rebuildList) {
							state->rebuildList();
						}
						return;
					}
					result.match([&](const MTPDmessages_messagesNotModified &) {
					}, [&](const auto &data) {
						state->session->data().processUsers(data.vusers());
						state->session->data().processChats(data.vchats());
						for (const auto &msg : data.vmessages().v) {
							msg.match([&](const MTPDmessage &m) {
								const auto id = int32(m.vid().v);
								if (id > 0 && (state->oldestMsgId == 0 || id < state->oldestMsgId)) {
									state->oldestMsgId = id;
								}
								DocumentData *doc = nullptr;
								if (const auto media = m.vmedia()) {
									media->match([&](const MTPDmessageMediaDocument &dm) {
										if (const auto docTl = dm.vdocument()) {
											doc = state->session->data().processDocument(
												*docTl,
												dm.valt_documents()).get();
										}
									}, [](const auto &) {});
								}
								if (!doc || !IsSupportedPluginExtension(doc->filename())) {
									return;
								}
								MarketplacePluginEntry entry;
								entry.msgId = id;
								entry.filename = SafePluginFilename(doc->filename(), id);
								entry.extension = PluginExtensionBadge(entry.filename);
								entry.sizeBytes = doc->size;
								entry.sizeText = FormatFileSizeText(doc->size);
								entry.document = doc;
								entry.fromMtproto = true;
								ParseBilingualMarketplaceText(qs(m.vmessage()), entry);
								MergeMarketplaceEntry(state->entriesByMsgId, std::move(entry));
							}, [](const auto &) {});
						}
					});
					if (state->rebuildList) {
						state->rebuildList();
					}
				}).fail([=](const MTP::Error &) {
					if (!weakBox) {
						return;
					}
					state->loadingMtproto = false;
					if (state->rebuildList) {
						state->rebuildList();
					}
				}).send();
			});
		};

		state->categoryButton->setClickedCallback([=] {
			const auto menu = new ::Ui::PopupMenu(
				box.get(),
				st::popupMenuWithIcons);
			menu->deleteOnHide(true);
			for (const auto &cat : kMarketplaceCategories) {
				const auto catId = QString::fromUtf8(cat.id);
				const auto label = Spark::Tr(cat.en, cat.ru, cat.de);
				menu->addAction(
					label,
					[=] {
						state->currentCategory = catId;
						state->categoryLabel = label;
						if (state->rebuildList) {
							state->rebuildList();
						}
					},
					(state->currentCategory == catId)
						? &st::menuIconMarkRead
						: nullptr);
			}
			menu->popup(QCursor::pos());
		});

		state->searchField->changes() | rpl::on_next([=] {
			if (state->rebuildList) {
				state->rebuildList();
			}
		}, state->searchField->lifetime());

		// Trigger both Web Catalog (instant) and MTProto history enrichment in parallel.
		if (state->fetchWebPage) {
			state->fetchWebPage(0);
		}
		if (state->fetchMtprotoHistory) {
			state->fetchMtprotoHistory(0);
		}
	});

	if (controller) {
		controller->show(std::move(box), ::Ui::LayerOption::KeepOther);
	} else {
		ShowBoxLayer(parent, std::move(box));
	}
}

class PluginManagerBox final : public ::Ui::BoxContent {
public:
	PluginManagerBox(QWidget *, AccountId accountId)
	: _accountId(accountId) {
	}

protected:
	void prepare() override;

private:
	void startRuntimeAndRefresh();
	void refreshList();
	void renderDiscovered(const QVector<PluginMeta> &discovered);
	void promptInstallFile();
	void installFromPath(const QString &sourcePath);

	AccountId _accountId = 0;
	::Ui::VerticalLayout *_listLayout = nullptr;
	rpl::variable<QString> _statusText = Spark::Tr(
		"Starting portable Python runtime…",
		"Запуск портативной среды Python…",
		"Portables Python wird gestartet…");
	bool _runtimeReady = false;

};

void PluginManagerBox::prepare() {
	setTitle(Spark::TrValue(
		"Spark Python Plugins",
		"Плагины Python (Spark)",
		"Spark-Python-Plugins"));
	setDimensions(st::boxWideWidth, st::boxMaxListHeight);

	addButton(
		Spark::TrValue("Close", "Закрыть", "Schließen"),
		[=] { closeBox(); });
	addLeftButton(
		Spark::TrValue(
			"Install .plugin…",
			"Установить .plugin…",
			".plugin installieren…"),
		[=] { promptInstallFile(); });

	auto content = object_ptr<::Ui::VerticalLayout>(this);
	const auto layout = content.data();

	::Ui::AddSkip(layout);
	::Ui::AddSubsectionTitle(
		layout,
		Spark::TrValue(
			"Plugin Management",
			"Управление плагинами",
			"Plugin-Verwaltung"));

	::Settings::AddButtonWithIcon(
		layout,
		Spark::TrValue(
			"Plugin Marketplace (@exteraPluginsSup)",
			"Магазин плагинов (@exteraPluginsSup)",
			"Plugin-Store (@exteraPluginsSup)"),
		st::settingsButtonLight,
		{ &st::menuIconShop }
	)->setClickedCallback([=] {
		const auto ctrl = ResolveSessionController(nullptr, this);
		const auto weak = base::make_weak(this);
		ShowPluginMarketplaceBoxImpl(ctrl, this, [weak] {
			if (weak) {
				weak->startRuntimeAndRefresh();
			}
		});
	});

	::Settings::AddButtonWithIcon(
		layout,
		Spark::TrValue(
			"Install Plugin File…",
			"Установить файл плагина…",
			"Plugin-Datei installieren…"),
		st::settingsButton,
		{ &st::menuIconAdd }
	)->setClickedCallback([=] {
		promptInstallFile();
	});

	::Settings::AddButtonWithIcon(
		layout,
		Spark::TrValue(
			"Open Plugins Folder",
			"Открыть папку плагинов",
			"Plugin-Ordner öffnen"),
		st::settingsButton,
		{ &st::menuIconShowInFolder }
	)->setClickedCallback([] {
		::File::Launch(SparkSettings::pluginsDir());
	});

	::Settings::AddButtonWithIcon(
		layout,
		Spark::TrValue(
			"Reload Plugins",
			"Перезагрузить плагины",
			"Plugins neu laden"),
		st::settingsButton,
		{ &st::menuIconRestore }
	)->setClickedCallback([=] {
		startRuntimeAndRefresh();
	});

	::Ui::AddSkip(layout);
	::Ui::AddDividerText(
		layout,
		Spark::TrValue(
			"Plugins execute Python code locally with your user permissions "
			"(not a security sandbox). Install and enable only plugins you "
			"have reviewed and trust.",
			"Плагины выполняют код Python локально с правами вашего пользователя "
			"(без песочницы). Устанавливайте и включайте только проверенные "
			"плагины, которым доверяете.",
			"Plugins führen Python-Code lokal mit Ihren Benutzerrechten aus "
			"(keine Sicherheits-Sandbox). Installieren und aktivieren Sie nur "
			"geprüfte Plugins, denen Sie vertrauen."));

	::Ui::AddSkip(layout);
	::Ui::AddSubsectionTitle(
		layout,
		Spark::TrValue(
			"Discovered Plugins",
			"Найденные плагины",
			"Gefundene Plugins"));

	layout->add(
		object_ptr<::Ui::FlatLabel>(
			layout,
			_statusText.value(),
			st::settingsExperimentalAbout),
		st::settingsExperimentalAboutPadding);

	_listLayout = layout->add(object_ptr<::Ui::VerticalLayout>(layout));
	::Ui::AddSkip(layout);

	setInnerWidget(std::move(content));

	startRuntimeAndRefresh();
}

void PluginManagerBox::startRuntimeAndRefresh() {
	if (!SparkSettings::pluginsEnabled()) {
		_runtimeReady = false;
		_statusText = Spark::Tr(
			"Python plugins are disabled in Spark Settings.",
			"Плагины Python отключены в настройках Spark.",
			"Python-Plugins sind in den Spark-Einstellungen deaktiviert.");
		if (_listLayout) {
			_listLayout->clear();
			if (_listLayout->width() > 0) {
				_listLayout->resizeToWidth(_listLayout->width());
			}
		}
		return;
	}
	_statusText = Spark::Tr(
		"Starting portable Python runtime…",
		"Запуск портативной среды Python…",
		"Portables Python wird gestartet…");
	const auto weak = base::make_weak(this);
	Plugins::PythonEngine::instance().requestStart([weak](bool ok) {
		if (!weak) {
			return;
		}
		weak->_runtimeReady = ok;
		if (ok) {
			weak->refreshList();
		} else {
			weak->_statusText = Spark::Tr(
				"Portable Python/SDK runtime is unavailable.",
				"Портативная среда Python/SDK недоступна.",
				"Portables Python/SDK ist nicht verfügbar.");
		}
	});
}

void PluginManagerBox::refreshList() {
	if (!_runtimeReady) {
		startRuntimeAndRefresh();
		return;
	}
	_statusText = Spark::Tr(
		"Scanning plugins directory…",
		"Сканирование папки плагинов…",
		"Plugin-Ordner wird durchsucht…");
	const auto weak = base::make_weak(this);
	Plugins::PythonEngine::instance().requestDiscover(
		[weak](QVector<PluginMeta> discovered) {
			if (weak) {
				weak->renderDiscovered(discovered);
			}
		});
}

void PluginManagerBox::renderDiscovered(const QVector<PluginMeta> &discovered) {
	if (!_listLayout) {
		return;
	}
	_listLayout->clear();

	if (discovered.isEmpty()) {
		_statusText = Spark::Tr(
			"0 plugins found in plugins directory.",
			"В папке плагинов найдено 0 плагинов.",
			"0 Plugins im Plugin-Ordner gefunden.");
		_listLayout->add(
			object_ptr<::Ui::FlatLabel>(
				_listLayout,
				Spark::Tr(
					"No Python plugins installed yet. Open \"Plugin Marketplace\" "
					"or use \"Install Plugin File\" above to import a trusted "
					".plugin, .elyx, .eaf, or .py file.",
					"Плагины Python ещё не установлены. Откройте «Магазин плагинов» "
					"или нажмите «Установить файл плагина» выше, чтобы импортировать "
					"проверенный файл .plugin, .elyx, .eaf или .py.",
					"Noch keine Python-Plugins installiert. Öffnen Sie den „Plugin-Store“ "
					"oder verwenden Sie oben „Plugin-Datei installieren“, um eine "
					"vertrauenswürdige .plugin-, .elyx-, .eaf- oder .py-Datei zu importieren."),
				st::settingsSearchNoResults),
			st::settingsSearchNoResultsPadding);
		if (_listLayout->width() > 0) {
			_listLayout->resizeToWidth(_listLayout->width());
		}
		return;
	}

	_statusText = (_accountId != 0)
		? Spark::Tr(
			"%1 plugin(s) discovered. Click a plugin to configure it.",
			"Найдено плагинов: %1. Нажмите на плагин для настройки.",
			"%1 Plugin(s) gefunden. Zum Konfigurieren auf ein Plugin klicken.")
			.arg(discovered.size())
		: Spark::Tr(
			"%1 plugin(s) discovered. Sign in to activate per-account plugins.",
			"Найдено плагинов: %1. Войдите в аккаунт для включения плагинов.",
			"%1 Plugin(s) gefunden. Melde dich an, um Plugins pro Konto zu aktivieren.")
			.arg(discovered.size());

	QSet<QString> loadedIds;
	for (const auto &loaded : Plugins::PythonEngine::instance().loadedPlugins()) {
		loadedIds.insert(loaded.id);
	}

	for (const auto &meta : discovered) {
		const auto isLoaded = loadedIds.contains(meta.id);
		const auto badge = !meta.enabled()
			? Spark::Tr("Rejected", "Отклонён", "Abgelehnt")
			: isLoaded
			? Spark::Tr("Active", "Активен", "Aktiv")
			: ProfileLabel(meta.profile);

		const auto row = ::Settings::AddButtonWithLabel(
			_listLayout,
			rpl::single(meta.name),
			(_accountId != 0 && meta.enabled())
				? rpl::single(QString())
				: rpl::single(badge),
			st::settingsButton,
			{ &st::menuIconExperimental });

		row->setClickedCallback([=, this] {
			PluginSettingsBox::Show(this, meta, _accountId);
		});

		if (_accountId != 0 && meta.enabled()) {
			const auto [toggle, checkView] = ::Settings::AddSeparatedToggle(
				row,
				st::settingsButton,
				isLoaded);

			toggle->clicks() | rpl::on_next([=, this] {
				const auto currentlyChecked = checkView->checked();
				if (!currentlyChecked) {
					const auto weak = base::make_weak(this);
					const auto viewPtr = checkView;
					PromptTrustAndEnablePlugin(
						this,
						meta,
						_accountId,
						[weak](const QString &msg) {
							if (weak) {
								weak->_statusText = msg;
							}
						},
						[weak, viewPtr](bool ok) {
							if (weak && viewPtr) {
								viewPtr->setChecked(ok, anim::type::normal);
							}
						});
				} else {
					const auto weak = base::make_weak(this);
					const auto viewPtr = checkView;
					Plugins::PythonEngine::instance().requestUnload(
						meta.id,
						_accountId,
						[weak, viewPtr, name = meta.name](bool ok) {
							if (!weak) {
								return;
							}
							if (ok) {
								viewPtr->setChecked(false, anim::type::normal);
								weak->_statusText = Spark::Tr(
									"Disabled %1.",
									"Плагин %1 отключён.",
									"%1 deaktiviert.").arg(name);
							} else {
								weak->_statusText = Spark::Tr(
									"Could not disable %1 for this account.",
									"Не удалось отключить %1 для этого аккаунта.",
									"%1 konnte für dieses Konto nicht deaktiviert werden.")
									.arg(name);
							}
							weak->showToast(weak->_statusText.current());
						});
				}
			}, toggle->lifetime());
		}

		auto details = u"v%1"_q.arg(meta.version);
		if (!meta.author.isEmpty()) {
			details += Spark::Tr(
				" · by %1",
				" · автор: %1",
				" · von %1").arg(meta.author);
		}
		details += u" · %1"_q.arg(ProfileLabel(meta.profile));
		if (!meta.description.isEmpty()) {
			details += u"\n%1"_q.arg(meta.description);
		}
		if (!meta.enabled() && !meta.rejectionReason.isEmpty()) {
			details += Spark::Tr(
				"\nReason: %1",
				"\nПричина: %1",
				"\nGrund: %1").arg(meta.rejectionReason);
		}
		_listLayout->add(
			object_ptr<::Ui::FlatLabel>(
				_listLayout,
				details,
				st::settingsExperimentalAbout),
			st::settingsExperimentalAboutPadding);
	}

	if (_listLayout->width() > 0) {
		_listLayout->resizeToWidth(_listLayout->width());
	}
}

void PluginManagerBox::promptInstallFile() {
	const auto pluginsRoot = SparkSettings::pluginsDir();
	if (cDialogLastPath().isEmpty() && QDir(pluginsRoot).exists()) {
		cSetDialogLastPath(pluginsRoot);
	}
	::FileDialog::GetOpenPath(
		this,
		Spark::Tr(
			"Select Spark or Extera Plugin",
			"Выберите плагин Spark или Extera",
			"Spark- oder Extera-Plugin auswählen"),
		Spark::Tr(
			"Spark & Extera Plugins (*.plugin *.elyx *.eaf *.py);;All Files (*.*)",
			"Плагины Spark и Extera (*.plugin *.elyx *.eaf *.py);;Все файлы (*.*)",
			"Spark- & Extera-Plugins (*.plugin *.elyx *.eaf *.py);;Alle Dateien (*.*)"),
		crl::guard(this, [=](::FileDialog::OpenResult &&result) {
			if (result.paths.isEmpty() || result.paths.front().isEmpty()) {
				return;
			}
			installFromPath(result.paths.front());
		}));
}

void PluginManagerBox::installFromPath(const QString &sourcePath) {
	const auto srcInfo = QFileInfo(sourcePath);
	if (!srcInfo.exists() || !srcInfo.isFile()) {
		showToast(Spark::Tr(
			"Selected plugin file does not exist.",
			"Выбранный файл плагина не существует.",
			"Die ausgewählte Plugin-Datei existiert nicht."));
		return;
	}
	const auto fileName = srcInfo.fileName();
	const auto destDir = SparkSettings::pluginsDir();
	const auto destPath = QDir(destDir).filePath(fileName);
	const auto sameFile = (QFileInfo(destPath).exists()
		&& srcInfo.canonicalFilePath() == QFileInfo(destPath).canonicalFilePath());

	if (sameFile) {
		showToast(Spark::Tr(
			"%1 is already in the plugins folder.",
			"Файл %1 уже находится в папке плагинов.",
			"%1 befindet sich bereits im Plugin-Ordner.").arg(fileName));
		startRuntimeAndRefresh();
		return;
	}

	const auto existsAlready = QFileInfo::exists(destPath);
	const auto confirmMsg = existsAlready
		? Spark::Tr(
			"Replace existing \"%1\" in your Spark plugins folder?\n\n"
			"Install only Python code you reviewed and trust.",
			"Заменить существующий файл «%1» в папке плагинов Spark?\n\n"
			"Устанавливайте только проверенный код Python, которому доверяете.",
			"Vorhandene Datei „%1“ im Spark-Plugin-Ordner ersetzen?\n\n"
			"Installieren Sie nur geprüften Python-Code, dem Sie vertrauen.")
			.arg(fileName)
		: Spark::Tr(
			"Copy \"%1\" into your Spark plugins folder?\n\n"
			"Plugins are not enabled until you explicitly trust and "
			"activate them.",
			"Скопировать «%1» в папку плагинов Spark?\n\n"
			"Плагины не запускаются, пока вы явно не разрешите их "
			"включение.",
			"„%1“ in den Spark-Plugin-Ordner kopieren?\n\n"
			"Plugins werden erst ausgeführt, wenn Sie ihnen ausdrücklich "
			"vertrauen und sie aktivieren.")
			.arg(fileName);

	getDelegate()->show(::Ui::MakeConfirmBox({
		.text = confirmMsg,
		.confirmed = crl::guard(this, [=](Fn<void()> close) {
			close();
			const auto weak = base::make_weak(this);
			crl::async([weak, destDir, destPath, sourcePath, fileName] {
				QDir().mkpath(destDir);
				if (QFile::exists(destPath)) {
					QFile::remove(destPath);
				}
				const auto copied = QFile::copy(sourcePath, destPath);
				crl::on_main(weak, [weak, copied, fileName] {
					if (copied) {
						weak->showToast(Spark::Tr(
							"Installed %1.",
							"Установлен плагин %1.",
							"%1 installiert.").arg(fileName));
						weak->startRuntimeAndRefresh();
					} else {
						weak->showToast(Spark::Tr(
							"Failed to copy %1 into plugins folder.",
							"Не удалось скопировать %1 в папку плагинов.",
							"%1 konnte nicht in den Plugin-Ordner kopiert werden.")
							.arg(fileName));
					}
				});
			});
		}),
		.confirmText = existsAlready
			? Spark::Tr("Replace", "Заменить", "Ersetzen")
			: Spark::Tr("Install", "Установить", "Installieren"),
		.title = Spark::Tr(
			"Install Python Plugin",
			"Установка плагина Python",
			"Python-Plugin installieren"),
	}));
}

} // namespace

PluginSettingsBox::PluginSettingsBox(
	QWidget *,
	PluginMeta meta,
	AccountId accountId,
	Fn<void()> onChanged)
: _meta(std::move(meta))
, _accountId(accountId)
, _onChanged(std::move(onChanged))
, _statusText(Spark::Tr(
	"Loading plugin configuration…",
	"Загрузка конфигурации плагина…",
	"Plugin-Konfiguration wird geladen…"))
, _pluginLoaded(IsPluginLoaded(_meta.id, _accountId)) {
}

PluginSettingsBox::~PluginSettingsBox() = default;

void PluginSettingsBox::Show(QWidget *parent, AccountId accountId) {
	ShowPluginManager(parent, accountId);
}

void PluginSettingsBox::Show(
		QWidget *parent,
		const PluginMeta &meta,
		AccountId accountId) {
	Show(parent, meta, accountId, nullptr);
}

void PluginSettingsBox::Show(
		QWidget *parent,
		const PluginMeta &meta,
		AccountId accountId,
		Fn<void()> onChanged) {
	if (SparkSettings::streamerMode()) {
		return;
	}
	const auto resolved = ResolvePluginAccountId(parent, accountId);
	ShowBoxLayer(
		parent,
		Box<PluginSettingsBox>(meta, resolved, std::move(onChanged)));
}

void PluginSettingsBox::prepare() {
	setTitle(rpl::single(_meta.name.isEmpty() ? _meta.id : _meta.name));
	setDimensions(st::boxWideWidth, st::boxMaxListHeight);

	addButton(
		Spark::TrValue("Close", "Закрыть", "Schließen"),
		[=] { closeBox(); });

	auto content = object_ptr<::Ui::VerticalLayout>(this);
	const auto layout = content.data();

	::Ui::AddSkip(layout);
	::Ui::AddSubsectionTitle(
		layout,
		Spark::TrValue(
			"Plugin Overview",
			"Обзор плагина",
			"Plugin-Übersicht"));

	auto summary = u"ID: %1 · v%2 · %3"_q.arg(
		_meta.id,
		_meta.version,
		ProfileLabel(_meta.profile));
	if (!_meta.author.isEmpty()) {
		summary += Spark::Tr(
			"\nAuthor: %1",
			"\nАвтор: %1",
			"\nAutor: %1").arg(_meta.author);
	}
	if (!_meta.description.isEmpty()) {
		summary += u"\n\n%1"_q.arg(_meta.description);
	}
	if (!_meta.enabled() && !_meta.rejectionReason.isEmpty()) {
		summary += Spark::Tr(
			"\n\nUnsupported: %1",
			"\n\nНе поддерживается: %1",
			"\n\nNicht unterstützt: %1").arg(_meta.rejectionReason);
	}
	if (!_meta.warnings.isEmpty()) {
		summary += Spark::Tr(
			"\n\nCompatibility notes:\n• %1",
			"\n\nПримечания о совместимости:\n• %1",
			"\n\nKompatibilitätshinweise:\n• %1").arg(
			_meta.warnings.join(u"\n• "_q));
	}

	const auto summaryLabel = layout->add(
		object_ptr<::Ui::FlatLabel>(layout, summary, st::boxLabel),
		st::boxRowPadding);
	summaryLabel->setSelectable(true);

	if (_accountId != 0 && _meta.enabled()) {
		::Ui::AddSkip(layout);
		const auto enableBtn = ::Settings::AddButtonWithIcon(
			layout,
			Spark::TrValue(
				"Enable Plugin for This Account",
				"Включить плагин для этого аккаунта",
				"Plugin für dieses Konto aktivieren"),
			st::settingsButtonNoIcon);
		enableBtn->toggleOn(_pluginLoaded.value());
		enableBtn->toggledChanges(
		) | rpl::filter([=](bool desired) {
			return desired != _pluginLoaded.current();
		}) | rpl::on_next([=](bool desired) {
			if (desired) {
				_pluginLoaded.force_assign(false);
				getDelegate()->show(::Ui::MakeConfirmBox({
					.text = Spark::Tr(
						"Enable \"%1\"?\n\nPlugins execute Python code "
						"locally with your user permissions (not sandboxed). "
						"Enable only code you trust.",
						"Включить «%1»?\n\nПлагины выполняют код Python "
						"локально с правами вашего пользователя (без песочницы). "
						"Включайте только код, которому доверяете.",
						"„%1“ aktivieren?\n\nPlugins führen Python-Code "
						"lokal mit Ihren Benutzerrechten aus (keine Sandbox). "
						"Aktivieren Sie nur Code, dem Sie vertrauen.")
						.arg(_meta.name),
					.confirmed = crl::guard(this, [=](Fn<void()> close) {
						close();
						_statusText = Spark::Tr(
							"Activating plugin…",
							"Активация плагина…",
							"Plugin wird aktiviert…");
						const auto weak = base::make_weak(this);
						Plugins::PythonEngine::instance().requestLoad(
							_meta,
							_accountId,
							[weak](bool ok) {
								if (!weak) {
									return;
								}
								weak->_pluginLoaded.force_assign(ok);
								weak->_statusText = ok
									? Spark::Tr(
										"Plugin enabled.",
										"Плагин включён.",
										"Plugin aktiviert.")
									: Spark::Tr(
										"Plugin failed to activate.",
										"Не удалось активировать плагин.",
										"Plugin konnte nicht aktiviert werden.");
								weak->showToast(weak->_statusText.current());
								weak->loadDescriptors();
								weak->refreshLogs();
							});
					}),
					.confirmText = Spark::Tr(
						"Trust & Enable",
						"Доверять и включить",
						"Vertrauen & aktivieren"),
					.title = Spark::Tr(
						"Trust Python Plugin",
						"Доверие плагину Python",
						"Python-Plugin vertrauen"),
				}));
			} else {
				const auto weak = base::make_weak(this);
				Plugins::PythonEngine::instance().requestUnload(
					_meta.id,
					_accountId,
					[weak](bool ok) {
						if (!weak) {
							return;
						}
						if (ok) {
							weak->_pluginLoaded.force_assign(false);
							weak->_statusText = Spark::Tr(
								"Plugin disabled.",
								"Плагин отключён.",
								"Plugin deaktiviert.");
							if (weak->_settingsLayout) {
								weak->_settingsLayout->clear();
								if (weak->_settingsLayout->width() > 0) {
									weak->_settingsLayout->resizeToWidth(
										weak->_settingsLayout->width());
								}
							}
						} else {
							weak->_pluginLoaded.force_assign(
								IsPluginLoaded(weak->_meta.id, weak->_accountId));
							weak->_statusText = Spark::Tr(
								"This account does not own the active plugin instance.",
								"Активный экземпляр плагина принадлежит другому аккаунту.",
								"Dieses Konto besitzt keine aktive Instanz dieses Plugins.");
						}
						if (weak->_onChanged) {
							weak->_onChanged();
						}
						weak->showToast(weak->_statusText.current());
						weak->refreshLogs();
					});
			}
		}, enableBtn->lifetime());

		const auto reloadBtn = ::Settings::AddButtonWithIcon(
			layout,
			Spark::TrValue(
				"Reload Plugin",
				"Перезагрузить плагин",
				"Plugin neu laden"),
			st::settingsButton,
			{ &st::menuIconRestore });
		reloadBtn->setClickedCallback([this] {
			reloadPlugin();
		});
	}

	if (!_meta.filePath.isEmpty()) {
		const auto uninstallBtn = ::Settings::AddButtonWithIcon(
			layout,
			Spark::TrValue(
				"Uninstall Plugin",
				"Удалить плагин",
				"Plugin deinstallieren"),
			st::settingsButtonLight,
			{ &st::menuIconDelete });
		uninstallBtn->setClickedCallback([this] {
			confirmUninstall();
		});
	}

	::Ui::AddSkip(layout);
	::Ui::AddDivider(layout);
	::Ui::AddSkip(layout);
	::Ui::AddSubsectionTitle(
		layout,
		Spark::TrValue(
			"Plugin Settings",
			"Настройки плагина",
			"Plugin-Einstellungen"));

	layout->add(
		object_ptr<::Ui::FlatLabel>(
			layout,
			_statusText.value(),
			st::settingsExperimentalAbout),
		st::settingsExperimentalAboutPadding);

	_settingsLayout = layout->add(object_ptr<::Ui::VerticalLayout>(layout));

	::Ui::AddSkip(layout);
	_logsLayout = layout->add(object_ptr<::Ui::VerticalLayout>(layout));
	::Ui::AddSkip(layout);

	setInnerWidget(std::move(content));

	loadDescriptors();
	refreshLogs();
}

void PluginSettingsBox::loadDescriptors() {
	if (!_meta.enabled()) {
		_statusText = _meta.rejectionReason.isEmpty()
			? Spark::Tr(
				"This plugin cannot be loaded on Spark Desktop.",
				"Этот плагин нельзя загрузить в Spark Desktop.",
				"Dieses Plugin kann in Spark Desktop nicht geladen werden.")
			: _meta.rejectionReason;
		return;
	}
	if (_accountId == 0) {
		_statusText = Spark::Tr(
			"Sign in to an account to edit plugin settings.",
			"Войдите в аккаунт, чтобы изменить настройки плагина.",
			"Melde dich bei einem Konto an, um Plugin-Einstellungen zu bearbeiten.");
		return;
	}
	const auto weak = base::make_weak(this);
	Plugins::PythonEngine::instance().requestSettings(
		_meta.id,
		_accountId,
		[weak](QJsonObject response) {
			if (weak) {
				weak->render(response);
			}
		});
}

void PluginSettingsBox::updateSetting(QString key, QJsonValue value) {
	const auto weak = base::make_weak(this);
	Plugins::PythonEngine::instance().requestSettingUpdate(
		_meta.id,
		_accountId,
		std::move(key),
		value,
		[weak](bool accepted) {
			if (!weak) {
				return;
			}
			weak->_statusText = accepted
				? Spark::Tr("Saved.", "Сохранено.", "Gespeichert.")
				: Spark::Tr(
					"Setting rejected; the plugin may be disabled or detached.",
					"Настройка отклонена; возможно, плагин отключён или отвязан.",
					"Einstellung abgelehnt; das Plugin ist möglicherweise deaktiviert oder getrennt.");
			if (!accepted) {
				weak->showToast(weak->_statusText.current());
			}
		});
}

void PluginSettingsBox::render(const QJsonObject &response) {
	if (!_settingsLayout) {
		return;
	}
	_settingsLayout->clear();

	const auto error = response.value(u"error"_q).toString();
	if (!error.isEmpty()) {
		_statusText = error;
		if (_settingsLayout->width() > 0) {
			_settingsLayout->resizeToWidth(_settingsLayout->width());
		}
		return;
	}

	const auto descriptors = response.value(u"settings"_q).toArray();
	_statusText = descriptors.isEmpty()
		? Spark::Tr(
			"This plugin defines no configurable settings.",
			"У этого плагина нет настраиваемых параметров.",
			"Dieses Plugin definiert keine konfigurierbaren Einstellungen.")
		: Spark::Tr(
			"Changes are saved immediately for this account.",
			"Изменения сохраняются сразу для этого аккаунта.",
			"Änderungen werden sofort für dieses Konto gespeichert.");

	for (const auto &entry : descriptors) {
		const auto descriptor = entry.toObject();
		const auto type = descriptor.value(u"type"_q).toString();
		const auto key = descriptor.value(u"key"_q).toString();
		const auto labelText = descriptor.value(u"label"_q).toString(
			descriptor.value(u"name"_q).toString(key));
		const auto value = descriptor.value(u"value"_q);

		if (type == u"header"_q) {
			::Ui::AddSkip(_settingsLayout);
			::Ui::AddSubsectionTitle(
				_settingsLayout,
				rpl::single(descriptor.value(u"text"_q).toString(labelText)));
		} else if (type == u"text"_q) {
			const auto textStr = descriptor.value(u"text"_q).toString(labelText);
			const auto subtextStr = descriptor.value(u"subtext"_q).toString();
			const auto combined = subtextStr.isEmpty()
				? textStr
				: (textStr.isEmpty()
					? subtextStr
					: (textStr + u"\n"_q + subtextStr));
			if (!combined.isEmpty()) {
				const auto lbl = _settingsLayout->add(
					object_ptr<::Ui::FlatLabel>(
						_settingsLayout,
						combined,
						st::boxLabel),
					st::boxRowPadding);
				lbl->setSelectable(true);
			}
		} else if (type == u"divider"_q) {
			const auto divText = descriptor.value(u"text"_q).toString();
			::Ui::AddSkip(_settingsLayout);
			if (!divText.isEmpty()) {
				::Ui::AddDividerText(_settingsLayout, rpl::single(divText));
			} else {
				::Ui::AddDivider(_settingsLayout);
			}
			::Ui::AddSkip(_settingsLayout);
		} else if (!key.isEmpty() && key != u"enabled"_q) {
			if (type == u"switch"_q) {
				const auto toggle = ::Settings::AddButtonWithIcon(
					_settingsLayout,
					rpl::single(labelText),
					st::settingsButtonNoIcon);
				toggle->toggleOn(rpl::single(value.toBool()));
				toggle->toggledChanges(
				) | rpl::on_next([this, key](bool checked) {
					updateSetting(key, checked);
				}, toggle->lifetime());
			} else if (type == u"input"_q || type == u"edittext"_q) {
				_settingsLayout->add(
					object_ptr<::Ui::FlatLabel>(
						_settingsLayout,
						labelText,
						st::settingsExperimentalTitle),
					st::settingsExperimentalTitlePadding);

				const auto placeholder = descriptor.value(u"placeholder"_q).toString(
					descriptor.value(u"hint"_q).toString());
				const auto initial = value.toString();
				const auto multiline = descriptor.value(u"multiline"_q).toBool(false);
				const auto field = _settingsLayout->add(
					object_ptr<::Ui::InputField>(
						_settingsLayout,
						st::defaultInputField,
						multiline
							? ::Ui::InputField::Mode::MultiLine
							: ::Ui::InputField::Mode::SingleLine,
						rpl::single(placeholder),
						initial),
					st::boxRowPadding);
				field->setMaxLength(std::clamp(
					descriptor.value(u"max_length"_q).toInt(4096),
					1,
					4096));
				const auto inputType = descriptor.value(
					u"input_type"_q).toString();
				if (inputType == u"password"_q) {
					field->setInputMethodHints(
						Qt::ImhSensitiveData
						| Qt::ImhHiddenText
						| Qt::ImhNoPredictiveText
						| Qt::ImhNoAutoUppercase);
				} else if (inputType == u"email"_q) {
					field->setInputMethodHints(
						Qt::ImhEmailCharactersOnly
						| Qt::ImhNoAutoUppercase
						| Qt::ImhNoPredictiveText);
				} else if (inputType == u"number"_q) {
					field->setInputMethodHints(
						Qt::ImhFormattedNumbersOnly
						| Qt::ImhNoPredictiveText);
				}

				const auto lastSaved = field->lifetime().make_state<QString>(
					initial);
				const auto commit = [this, key, field, lastSaved] {
					const auto current = field->getLastText();
					if (current != *lastSaved) {
						*lastSaved = current;
						updateSetting(key, current);
					}
				};
				field->submits(
				) | rpl::on_next([=](Qt::KeyboardModifiers) {
					commit();
				}, field->lifetime());
				field->focusedChanges(
				) | rpl::filter([](bool focused) {
					return !focused;
				}) | rpl::on_next([=](bool) {
					commit();
				}, field->lifetime());
			} else if (type == u"selector"_q) {
				const auto optionsJson = descriptor.value(
					u"options"_q).toArray();
				if (optionsJson.isEmpty()) {
					continue;
				}
				auto optionLabels = std::vector<QString>();
				auto optionValues = std::vector<QJsonValue>();
				auto initialIndex = 0;
				for (auto i = 0; i < optionsJson.size(); ++i) {
					const auto opt = optionsJson[i].toObject();
					const auto optVal = opt.value(u"value"_q);
					optionLabels.push_back(opt.value(u"label"_q).toString());
					optionValues.push_back(optVal);
					if (optVal == value) {
						initialIndex = i;
					}
				}
				const auto selectedIdx = _settingsLayout->lifetime()
					.make_state<int>(initialIndex);
				const auto currentLabel = _settingsLayout->lifetime()
					.make_state<rpl::variable<QString>>(
						optionLabels[initialIndex]);

				const auto btn = ::Settings::AddButtonWithLabel(
					_settingsLayout,
					rpl::single(labelText),
					currentLabel->value(),
					st::settingsButtonNoIcon);
				btn->setClickedCallback([=, this] {
					getDelegate()->show(Box([=, this](
							not_null<::Ui::GenericBox*> box) {
						::SingleChoiceBox(box, {
							.title = rpl::single(labelText),
							.options = optionLabels,
							.initialSelection = *selectedIdx,
							.callback = crl::guard(this, [=, this](int idx) {
								if (idx >= 0
									&& idx < int(optionValues.size())) {
									*selectedIdx = idx;
									*currentLabel = optionLabels[idx];
									updateSetting(key, optionValues[idx]);
								}
							}),
						});
					}));
				});
			}
		}
	}

	if (_settingsLayout->width() > 0) {
		_settingsLayout->resizeToWidth(_settingsLayout->width());
	}
}

void PluginSettingsBox::reloadPlugin() {
	if (_accountId == 0 || !_meta.enabled()) {
		return;
	}
	const auto weak = base::make_weak(this);
	_statusText = Spark::Tr(
		"Reloading plugin…",
		"Перезагрузка плагина…",
		"Plugin wird neu geladen…");
	Plugins::PythonEngine::instance().requestReload(
		_meta,
		_accountId,
		[weak](bool ok) {
			if (!weak) {
				return;
			}
			weak->_pluginLoaded.force_assign(
				IsPluginLoaded(weak->_meta.id, weak->_accountId));
			weak->_statusText = ok
				? Spark::Tr(
					"Plugin reloaded.",
					"Плагин перезагружен.",
					"Plugin neu geladen.")
				: Spark::Tr(
					"Failed to reload plugin. Check logs below.",
					"Не удалось перезагрузить плагин. Проверьте логи ниже.",
					"Plugin konnte nicht neu geladen werden. Logs unten prüfen.");
			weak->showToast(weak->_statusText.current());
			if (weak->_onChanged) {
				weak->_onChanged();
			}
			weak->loadDescriptors();
			weak->refreshLogs();
		});
}

void PluginSettingsBox::confirmUninstall() {
	const auto weak = base::make_weak(this);
	const auto name = _meta.name.isEmpty() ? _meta.id : _meta.name;
	getDelegate()->show(::Ui::MakeConfirmBox({
		.text = Spark::Tr(
			"Uninstall \"%1\"?\n\nThe plugin will be unloaded from all accounts "
			"and its file will be removed from your Spark plugins folder.",
			"Удалить «%1»?\n\nПлагин будет выгружен из всех аккаунтов, а его файл "
			"удалён из папки плагинов Spark.",
			"„%1“ deinstallieren?\n\nDas Plugin wird aus allen Konten entladen "
			"und seine Datei aus dem Spark-Plugin-Ordner entfernt.").arg(name),
		.confirmed = [=](Fn<void()> close) {
			close();
			if (!weak) {
				return;
			}
			const auto filePath = weak->_meta.filePath;
			const auto pluginId = weak->_meta.id;
			crl::async([weak, filePath, pluginId, name] {
				QString err;
				const bool ok = Plugins::PythonEngine::instance().uninstallPlugin(
					filePath,
					pluginId,
					&err);
				crl::on_main(weak, [weak, ok, err, name] {
					if (!weak) {
						return;
					}
					if (!ok) {
						weak->showToast(err.isEmpty()
							? Spark::Tr(
								"Failed to uninstall %1.",
								"Не удалось удалить %1.",
								"%1 konnte nicht deinstalliert werden.").arg(name)
							: err);
						return;
					}
					if (weak->_onChanged) {
						weak->_onChanged();
					}
					weak->showToast(Spark::Tr(
						"Uninstalled %1.",
						"Плагин %1 удалён.",
						"%1 deinstalliert.").arg(name));
					weak->closeBox();
				});
			});
		},
		.confirmText = Spark::TrValue("Uninstall", "Удалить", "Deinstallieren"),
		.confirmStyle = &st::attentionBoxButton,
	}));
}

void PluginSettingsBox::refreshLogs() {
	if (!_logsLayout) {
		return;
	}
	_logsLayout->clear();
	const auto logs = Plugins::PythonEngine::instance().consoleLog(_meta.id);
	::Ui::AddDivider(_logsLayout);
	::Ui::AddSkip(_logsLayout);
	::Ui::AddSubsectionTitle(
		_logsLayout,
		Spark::TrValue(
			"Console & Tracebacks",
			"Консоль и ошибки (Traceback)",
			"Konsole & Tracebacks"));
	if (!logs.isEmpty()) {
		const auto logLabel = _logsLayout->add(
			object_ptr<::Ui::FlatLabel>(
				_logsLayout,
				logs,
				st::settingsExperimentalAbout),
			st::boxRowPadding);
		logLabel->setSelectable(true);

		const auto copyBtn = ::Settings::AddButtonWithIcon(
			_logsLayout,
			Spark::TrValue(
				"Copy Console Logs",
				"Скопировать логи консоли",
				"Konsolen-Logs kopieren"),
			st::settingsButtonLight,
			{ &st::menuIconCopy });
		copyBtn->setClickedCallback([this, logs] {
			QGuiApplication::clipboard()->setText(logs);
			showToast(Spark::Tr(
				"Plugin logs copied to clipboard.",
				"Логи плагина скопированы в буфер обмена.",
				"Plugin-Logs in die Zwischenablage kopiert."));
		});

		const auto clearBtn = ::Settings::AddButtonWithIcon(
			_logsLayout,
			Spark::TrValue(
				"Clear Logs",
				"Очистить логи",
				"Logs leeren"),
			st::settingsButtonLight,
			{ &st::menuIconDelete });
		clearBtn->setClickedCallback([this] {
			Plugins::PythonEngine::instance().clearConsoleLog(_meta.id);
			refreshLogs();
		});
	} else {
		_logsLayout->add(
			object_ptr<::Ui::FlatLabel>(
				_logsLayout,
				Spark::TrValue(
					"No console output or errors recorded yet.",
					"Сообщений консоли или ошибок пока нет.",
					"Noch keine Konsolenausgabe oder Fehler aufgezeichnet."),
				st::boxDividerLabel),
			st::boxRowPadding);
	}
	if (_logsLayout->width() > 0) {
		_logsLayout->resizeToWidth(_logsLayout->width());
	}
}

void ShowPluginManager(QWidget *parent, AccountId accountId) {
	if (SparkSettings::streamerMode()) {
		return;
	}
	const auto resolved = ResolvePluginAccountId(parent, accountId);
	ShowBoxLayer(parent, Box<PluginManagerBox>(resolved));
}

void ShowPluginMarketplaceBox(
		Window::SessionController *controller,
		QWidget *parent) {
	ShowPluginMarketplaceBoxImpl(controller, parent, nullptr);
}

bool IsSupportedPluginFilePath(const QString &filePath) {
	const auto lower = filePath.trimmed().toLower();
	return lower.endsWith(QStringLiteral(".plugin"))
		|| lower.endsWith(QStringLiteral(".elyx"))
		|| lower.endsWith(QStringLiteral(".eaf"));
}

void InstallPluginFromLocalFile(
		Window::SessionController *controller,
		QWidget *fallbackParent,
		const QString &sourceFilePath) {
	if (SparkSettings::streamerMode()) {
		return;
	}
	const QFileInfo srcInfo(sourceFilePath);
	if (!srcInfo.exists() || !srcInfo.isFile() || !IsSupportedPluginFilePath(sourceFilePath)) {
		if (controller) {
			controller->showToast(Spark::Tr(
				"Unsupported or missing Spark plugin file.",
				"Неподдерживаемый или отсутствующий файл плагина Spark.",
				"Nicht unterstützte oder fehlende Spark-Plugin-Datei."));
		}
		return;
	}

	const auto pluginsDir = SparkSettings::pluginsDir();
	QDir().mkpath(pluginsDir);
	const auto destPath = QDir(pluginsDir).filePath(srcInfo.fileName());
	const bool sameFile = (srcInfo.absoluteFilePath().compare(
		QFileInfo(destPath).absoluteFilePath(),
		Qt::CaseInsensitive) == 0);
	if (!sameFile) {
		if (QFile::exists(destPath)) {
			QFile::remove(destPath);
		}
		if (!QFile::copy(sourceFilePath, destPath)) {
			if (controller) {
				controller->showToast(Spark::Tr(
					"Failed to copy plugin into Spark plugins directory.",
					"Не удалось скопировать плагин в папку плагинов Spark.",
					"Plugin konnte nicht in den Spark-Plugin-Ordner kopiert werden."));
			}
			return;
		}
	}

	const AccountId accountId = controller
		? static_cast<AccountId>(controller->session().userId().bare)
		: ResolvePluginAccountId(fallbackParent, 0);
	const auto weakCtrl = base::make_weak(controller);
	const QPointer<QWidget> parentGuard(fallbackParent);

	const auto showConfirm = [weakCtrl, parentGuard, accountId, destPath] {
		auto &engine = Plugins::PythonEngine::instance();
		const auto meta = engine.classify(destPath);
		auto box = Box([=](not_null<::Ui::GenericBox*> box) {
			box->setWidth(st::boxWideWidth);
			box->setTitle(Spark::TrValue(
				"Install Spark Plugin",
				"Установка плагина Spark",
				"Spark-Plugin installieren"));
			const auto title = meta.name.isEmpty() ? QFileInfo(destPath).fileName() : meta.name;
			const auto author = meta.author.isEmpty()
				? Spark::Tr("Unknown", "Неизвестно", "Unbekannt")
				: meta.author;
			box->addRow(
				object_ptr<::Ui::FlatLabel>(
					box,
					rpl::single(Spark::Tr(
						"Saved \"%1\" (v%2) by %3 to your plugins folder.\n\nPython plugins run in-process with local permissions. Enable it now?",
						"Плагин «%1» (v%2) от %3 сохранён в папку плагинов.\n\nPython-плагины выполняются в процессе с локальными правами. Включить сейчас?",
						"„%1“ (v%2) von %3 wurde im Plugin-Ordner gespeichert.\n\nPython-Plugins laufen im Prozess mit lokalen Rechten. Jetzt aktivieren?")
						.arg(title, meta.version, author)),
					st::boxLabel),
				st::boxRowPadding);
			if (!meta.description.isEmpty()) {
				box->addRow(
					object_ptr<::Ui::FlatLabel>(
						box,
						rpl::single(meta.description.left(320)),
						st::boxDividerLabel),
					st::boxRowPadding);
			}
			if (meta.enabled()) {
				box->addButton(
					Spark::TrValue("Enable Now", "Включить", "Jetzt aktivieren"),
					[box, weakCtrl, meta, accountId, title] {
						SparkSettings::setPluginsEnabled(true);
						auto &eng = Plugins::PythonEngine::instance();
						const bool loaded = eng.isPluginLoaded(accountId, meta.id);
						auto doneCb = [weakCtrl, title](bool ok) {
							if (const auto c = weakCtrl.get()) {
								c->showToast(ok
									? Spark::Tr(
										"Plugin enabled: %1",
										"Плагин включён: %1",
										"Plugin aktiviert: %1").arg(title)
									: Spark::Tr(
										"Plugin installed, but failed to load (check Plugin Dev Console).",
										"Плагин установлен, но не удалось загрузить (проверьте консоль плагинов).",
										"Plugin installiert, aber Laden fehlgeschlagen (Konsole prüfen)."));
							}
						};
						if (loaded) {
							eng.requestReload(meta, accountId, std::move(doneCb));
						} else {
							eng.requestLoad(meta, accountId, std::move(doneCb));
						}
						box->closeBox();
					});
			} else {
				box->addRow(
					object_ptr<::Ui::FlatLabel>(
						box,
						rpl::single(meta.rejectionReason),
						st::boxDividerLabel),
					st::boxRowPadding);
			}
			box->addLeftButton(
				Spark::TrValue("Plugin Manager", "Менеджер", "Manager"),
				[box, weakCtrl, parentGuard, accountId] {
					box->closeBox();
					QWidget *p = weakCtrl ? weakCtrl->widget().get() : parentGuard.data();
					ShowPluginManager(p, accountId);
				});
			box->addButton(
				Spark::TrValue("Close", "Закрыть", "Schließen"),
				[box] { box->closeBox(); });
		});
		if (const auto c = weakCtrl.get()) {
			c->show(std::move(box), ::Ui::LayerOption::KeepOther);
		} else {
			ShowBoxLayer(parentGuard.data(), std::move(box));
		}
	};

	auto &engine = Plugins::PythonEngine::instance();
	if (!engine.running()) {
		engine.requestStart([showConfirm](bool) {
			crl::on_main([showConfirm] { showConfirm(); });
		});
	} else {
		showConfirm();
	}
}

#else // SPARK_DESKTOP_BUILD

PluginSettingsBox::PluginSettingsBox(
	QWidget *parent,
	PluginMeta meta,
	AccountId accountId)
: QDialog(parent)
, _meta(std::move(meta))
, _accountId(accountId) {
	setAttribute(Qt::WA_DeleteOnClose);
	setProperty("sparkSensitiveOverlay", true);
	setWindowTitle(
		Spark::Tr(
			"Spark — Plugin Settings: %1",
			"Spark — Настройки плагина: %1",
			"Spark — Plugin-Einstellungen: %1").arg(_meta.name));
	_layout = new QVBoxLayout(this);
	_status = new QLabel(
		Spark::Tr(
			"Loading this account's plugin settings…",
			"Загрузка настроек плагина для этого аккаунта…",
			"Plugin-Einstellungen dieses Kontos werden geladen…"),
		this);
	_status->setWordWrap(true);
	_status->setTextFormat(Qt::PlainText);
	_layout->addWidget(_status);
	const auto guard = QPointer<PluginSettingsBox>(this);
	Plugins::PythonEngine::instance().requestSettings(
		_meta.id,
		_accountId,
		[guard](QJsonObject response) {
			if (guard) {
				guard->render(response);
			}
		});
}

void PluginSettingsBox::Show(QWidget *parent, AccountId accountId) {
	ShowPluginManager(parent, accountId);
}

void PluginSettingsBox::Show(
		QWidget *parent,
		const PluginMeta &meta,
		AccountId accountId) {
	if (!parent || SparkSettings::streamerMode()) {
		return;
	}
	if (!accountId) {
		accountId = host().activeAccountId();
	}
	const auto box = new PluginSettingsBox(parent, meta, accountId);
	box->show();
}

void PluginSettingsBox::updateSetting(QString key, QJsonValue value) {
	const auto guard = QPointer<PluginSettingsBox>(this);
	Plugins::PythonEngine::instance().requestSettingUpdate(
		_meta.id,
		_accountId,
		std::move(key),
		value,
		[guard](bool accepted) {
			if (guard) {
				guard->_status->setText(accepted
					? Spark::Tr("Saved.", "Сохранено.", "Gespeichert.")
					: Spark::Tr(
						"Setting rejected; the plugin may have been disabled or detached.",
						"Настройка отклонена; возможно, плагин был отключён или отвязан.",
						"Einstellung abgelehnt; das Plugin wurde möglicherweise deaktiviert oder getrennt."));
			}
		});
}

void PluginSettingsBox::render(const QJsonObject &response) {
	const auto error = response.value(QStringLiteral("error")).toString();
	if (!error.isEmpty()) {
		_status->setText(error);
		return;
	}
	const auto descriptors = response.value(QStringLiteral("settings")).toArray();
	_status->setText(descriptors.isEmpty()
		? Spark::Tr(
			"This plugin defines no settings.",
			"У этого плагина нет настроек.",
			"Dieses Plugin definiert keine Einstellungen.")
		: Spark::Tr(
			"Changes are saved for this loaded plugin instance.",
			"Изменения сохраняются для этого запущенного экземпляра плагина.",
			"Änderungen werden für diese geladene Plugin-Instanz gespeichert."));
	for (const auto &entry : descriptors) {
		const auto descriptor = entry.toObject();
		const auto type = descriptor.value(QStringLiteral("type")).toString();
		const auto key = descriptor.value(QStringLiteral("key")).toString();
		const auto labelText = descriptor.value(QStringLiteral("label")).toString(
			descriptor.value(QStringLiteral("name")).toString(key));
		const auto value = descriptor.value(QStringLiteral("value"));
		if (type == QStringLiteral("header") || type == QStringLiteral("text")) {
			const auto label = new QLabel(
				descriptor.value(QStringLiteral("text")).toString(labelText),
				this);
			label->setWordWrap(true);
			label->setTextFormat(Qt::PlainText);
			_layout->addWidget(label);
		} else if (type == QStringLiteral("divider")) {
			const auto line = new QFrame(this);
			line->setFrameShape(QFrame::HLine);
			_layout->addWidget(line);
		} else if (!key.isEmpty() && key != QStringLiteral("enabled")) {
			if (type == QStringLiteral("switch")) {
				const auto field = new QCheckBox(labelText, this);
				field->setChecked(value.toBool());
				_layout->addWidget(field);
				connect(field, &QCheckBox::toggled, this, [this, key](bool checked) {
					updateSetting(key, checked);
				});
			} else if (type == QStringLiteral("input") || type == QStringLiteral("edittext")) {
				const auto label = new QLabel(labelText, this);
				label->setTextFormat(Qt::PlainText);
				_layout->addWidget(label);
				const auto field = new QLineEdit(value.toString(), this);
				field->setPlaceholderText(
					descriptor.value(QStringLiteral("placeholder")).toString(
						descriptor.value(QStringLiteral("hint")).toString()));
				field->setMaxLength(std::clamp(
					descriptor.value(QStringLiteral("max_length")).toInt(4096),
					1,
					4096));
				const auto inputType = descriptor.value(
					QStringLiteral("input_type")).toString();
				if (inputType == QStringLiteral("password")) {
					field->setEchoMode(QLineEdit::Password);
					field->setInputMethodHints(Qt::ImhSensitiveData);
				} else if (inputType == QStringLiteral("email")) {
					field->setInputMethodHints(
						Qt::ImhEmailCharactersOnly
						| Qt::ImhNoAutoUppercase
						| Qt::ImhNoPredictiveText);
				} else if (inputType == QStringLiteral("number")) {
					field->setInputMethodHints(
						Qt::ImhFormattedNumbersOnly
						| Qt::ImhNoPredictiveText);
				}
				_layout->addWidget(field);
				connect(field, &QLineEdit::editingFinished, this, [this, key, field] {
					updateSetting(key, field->text());
				});
			} else if (type == QStringLiteral("selector")) {
				const auto label = new QLabel(labelText, this);
				label->setTextFormat(Qt::PlainText);
				_layout->addWidget(label);
				const auto field = new QComboBox(this);
				const auto options = descriptor.value(
					QStringLiteral("options")).toArray();
				for (auto i = 0; i < options.size(); ++i) {
					const auto option = options[i].toObject();
					field->addItem(option.value(QStringLiteral("label")).toString());
					if (option.value(QStringLiteral("value")) == value) {
						field->setCurrentIndex(i);
					}
				}
				_layout->addWidget(field);
				connect(
					field,
					&QComboBox::currentIndexChanged,
					this,
					[this, key, options](int index) {
						if (index >= 0 && index < options.size()) {
							updateSetting(
								key,
								options[index].toObject().value(QStringLiteral("value")));
						}
					});
			}
		}
	}
}

void ShowPluginManager(QWidget *parent, AccountId accountId) {
	if (!parent || SparkSettings::streamerMode()) {
		return;
	}
	const auto box = new QDialog(parent);
	box->setAttribute(Qt::WA_DeleteOnClose);
	box->setProperty("sparkSensitiveOverlay", true);
	box->setWindowTitle(Spark::Tr(
		"Spark — trusted Python plugins",
		"Spark — доверенные плагины Python",
		"Spark — vertrauenswürdige Python-Plugins"));
	const auto layout = new QVBoxLayout(box);
	const auto warning = new QLabel(
		Spark::Tr(
			"Plugins are NOT sandboxed. Enable only code you trust. "
			"Native message/app events and settings are supported; "
			"Android UI/Xposed hooks are not.",
			"Плагины НЕ изолированы в песочнице. Включайте только код, которому "
			"доверяете. Поддерживаются нативные события сообщений/приложения и "
			"настройки; хуки Android UI/Xposed не поддерживаются.",
			"Plugins laufen NICHT in einer Sandbox. Aktivieren Sie nur Code, "
			"dem Sie vertrauen. Native Nachrichten-/App-Ereignisse und "
			"Einstellungen werden unterstützt; Android-UI/Xposed-Hooks nicht."),
		box);
	warning->setWordWrap(true);
	warning->setTextFormat(Qt::PlainText);
	layout->addWidget(warning);
	const auto list = new QListWidget(box);
	layout->addWidget(list);
	const auto status = new QLabel(
		Spark::Tr(
			"Starting portable Python…",
			"Запуск портативного Python…",
			"Portables Python wird gestartet…"),
		box);
	status->setWordWrap(true);
	status->setTextFormat(Qt::PlainText);
	layout->addWidget(status);
	const auto enable = new QPushButton(
		Spark::Tr(
			"Trust and enable selected plugin",
			"Доверять и включить выбранный плагин",
			"Ausgewähltem Plugin vertrauen & aktivieren"),
		box);
	const auto disable = new QPushButton(
		Spark::Tr(
			"Disable selected plugin",
			"Отключить выбранный плагин",
			"Ausgewähltes Plugin deaktivieren"),
		box);
	const auto settings = new QPushButton(
		Spark::Tr(
			"Selected plugin settings",
			"Настройки выбранного плагина",
			"Einstellungen des ausgewählten Plugins"),
		box);
	layout->addWidget(enable);
	layout->addWidget(disable);
	layout->addWidget(settings);
	enable->setEnabled(false);
	disable->setEnabled(false);
	settings->setEnabled(false);
	const auto account = accountId ? accountId : host().activeAccountId();
	const auto guard = QPointer<QDialog>(box);
	const auto metas = std::make_shared<QVector<PluginMeta>>();
	const auto refresh = [guard, list, status, metas] {
		Plugins::PythonEngine::instance().requestDiscover(
			[guard, list, status, metas](QVector<PluginMeta> discovered) {
				if (!guard) {
					return;
				}
				*metas = std::move(discovered);
				list->clear();
				for (const auto &meta : *metas) {
					list->addItem(meta.name + (meta.enabled()
						? QString()
						: Spark::Tr(
							" [unsupported/rejected]",
							" [не поддерживается/отклонён]",
							" [nicht unterstützt/abgelehnt]")));
				}
				status->setText(
					Spark::Tr(
						"%1 discovered plugin(s); no code executes until trusted activation.",
						"Найдено плагинов: %1; код не выполняется до явного включения.",
						"%1 Plugin(s) gefunden; bis zur vertrauenswürdigen Aktivierung wird kein Code ausgeführt.")
						.arg(metas->size()));
			});
	};
	QObject::connect(enable, &QPushButton::clicked, box, [guard, list, status, metas, account] {
		const auto row = list->currentRow();
		if (!guard || !account || row < 0 || row >= metas->size()) {
			return;
		}
		const auto meta = (*metas)[row];
		if (!meta.enabled()) {
			status->setText(meta.rejectionReason);
			return;
		}
		if (QMessageBox::warning(
			guard,
			Spark::Tr(
				"Trust plugin code?",
				"Доверять коду плагина?",
				"Plugin-Code vertrauen?"),
			Spark::Tr(
				"This executes arbitrary Python with your process/files/network permissions. It is not a security sandbox. Enable only code you reviewed and trust.",
				"Плагин выполняет произвольный код Python с правами вашего процесса, файлов и сети. Это не песочница. Включайте только проверенный код, которому доверяете.",
				"Dies führt beliebigen Python-Code mit Ihren Prozess-, Datei- und Netzwerkrechten aus. Es ist keine Sandbox. Aktivieren Sie nur geprüften Code, dem Sie vertrauen."),
			QMessageBox::Yes | QMessageBox::No,
			QMessageBox::No) != QMessageBox::Yes) {
			return;
		}
		status->setText(Spark::Tr(
			"Activating on Python worker…",
			"Активация в обработчике Python…",
			"Aktivierung im Python-Worker…"));
		Plugins::PythonEngine::instance().requestLoad(meta, account, [guard, status](bool ok) {
			if (guard) {
				status->setText(ok
					? Spark::Tr("Plugin enabled.", "Плагин включён.", "Plugin aktiviert.")
					: Spark::Tr(
						"Plugin rejected or failed; not enabled.",
						"Плагин отклонён или вызвал ошибку; не включён.",
						"Plugin abgelehnt oder fehlgeschlagen; nicht aktiviert."));
			}
		});
	});
	QObject::connect(disable, &QPushButton::clicked, box, [guard, list, status, metas, account] {
		const auto row = list->currentRow();
		if (!guard || row < 0 || row >= metas->size()) {
			return;
		}
		Plugins::PythonEngine::instance().requestUnload((*metas)[row].id, account, [guard, status](bool ok) {
			if (guard) {
				status->setText(ok
					? Spark::Tr("Plugin disabled.", "Плагин отключён.", "Plugin deaktiviert.")
					: Spark::Tr(
						"This account does not own an enabled instance of this plugin.",
						"У этого аккаунта нет активного экземпляра данного плагина.",
						"Dieses Konto besitzt keine aktivierte Instanz dieses Plugins."));
			}
		});
	});
	QObject::connect(settings, &QPushButton::clicked, box, [guard, list, metas, account] {
		const auto row = list->currentRow();
		if (guard && row >= 0 && row < metas->size()) {
			PluginSettingsBox::Show(guard, (*metas)[row], account);
		}
	});
	Plugins::PythonEngine::instance().requestStart(
		[guard, enable, disable, settings, status, refresh, account](bool ok) {
			if (!guard) {
				return;
			}
			enable->setEnabled(ok && account);
			disable->setEnabled(ok && account);
			settings->setEnabled(ok && account);
			if (ok) {
				refresh();
			} else {
				status->setText(
					Spark::Tr(
						"Portable Python/SDK is unavailable or plugins are disabled.",
						"Портативная среда Python/SDK недоступна или плагины отключены.",
						"Portables Python/SDK ist nicht verfügbar oder Plugins sind deaktiviert."));
			}
		});
	box->show();
}

#endif // SPARK_DESKTOP_BUILD

} // namespace Spark::Ui
