#include "spark/spark_i18n.h"

#include <QtCore/QLocale>

#if defined(SPARK_DESKTOP_BUILD)
#include "lang/lang_instance.h"
#include <rpl/rpl.h>
#endif // SPARK_DESKTOP_BUILD

namespace Spark {
namespace {

[[nodiscard]] UiLang MatchCode(const QString &raw) {
	const auto code = raw.trimmed().toLower();
	if (code.isEmpty()) {
		return UiLang::En;
	}
	if (code == QStringLiteral("de")
		|| code.startsWith(QStringLiteral("de-"))
		|| code.startsWith(QStringLiteral("de_"))) {
		return UiLang::De;
	}
	if (code == QStringLiteral("ru")
		|| code.startsWith(QStringLiteral("ru-"))
		|| code.startsWith(QStringLiteral("ru_"))
		|| code == QStringLiteral("be")
		|| code.startsWith(QStringLiteral("be-"))
		|| code == QStringLiteral("kk")
		|| code.startsWith(QStringLiteral("kk-"))) {
		return UiLang::Ru;
	}
	return UiLang::En;
}

[[nodiscard]] bool IsSupportedNonEn(const QString &raw) {
	const auto code = raw.trimmed().toLower();
	return code == QStringLiteral("de")
		|| code.startsWith(QStringLiteral("de-"))
		|| code.startsWith(QStringLiteral("de_"))
		|| code == QStringLiteral("ru")
		|| code.startsWith(QStringLiteral("ru-"))
		|| code.startsWith(QStringLiteral("ru_"))
		|| code == QStringLiteral("be")
		|| code.startsWith(QStringLiteral("be-"))
		|| code == QStringLiteral("kk")
		|| code.startsWith(QStringLiteral("kk-"));
}

} // namespace

UiLang CurrentUiLang() {
	const auto forced = qEnvironmentVariable("SPARK_FORCE_LANG").trimmed().toLower();
	if (!forced.isEmpty()) {
		if (forced == QStringLiteral("en")) {
			return UiLang::En;
		}
		if (IsSupportedNonEn(forced)) {
			return MatchCode(forced);
		}
	}

#if defined(SPARK_DESKTOP_BUILD)
	auto &inst = Lang::GetInstance();
	const auto id = inst.id().trimmed().toLower();
	if (id == QStringLiteral("en")
		|| id.startsWith(QStringLiteral("en-"))
		|| id.startsWith(QStringLiteral("en_"))) {
		return UiLang::En;
	}
	if (IsSupportedNonEn(id)) {
		return MatchCode(id);
	}
	const auto base = inst.baseId().trimmed().toLower();
	if (IsSupportedNonEn(base)) {
		return MatchCode(base);
	}
	// Fallback for custom local .strings packs (#custom) where id/baseId have no ISO prefix.
	const auto native = inst.nativeName().trimmed().toLower();
	if (native.contains(QStringLiteral("русск"))) {
		return UiLang::Ru;
	}
	if (native.contains(QStringLiteral("deutsch"))) {
		return UiLang::De;
	}
	const auto probe = inst.getNonDefaultValue(QByteArrayLiteral("lng_menu_settings")).trimmed();
	if (probe == QStringLiteral("Настройки")) {
		return UiLang::Ru;
	}
	if (probe == QStringLiteral("Einstellungen")) {
		return UiLang::De;
	}
	if (id.isEmpty()) {
		const auto sys = inst.systemLangCode();
		if (IsSupportedNonEn(sys)) {
			return MatchCode(sys);
		}
	}
	return UiLang::En;
#else
	const auto sys = QLocale::system().name();
	return IsSupportedNonEn(sys) ? MatchCode(sys) : UiLang::En;
#endif
}

QString Tr(
		const char *en,
		const char *ru,
		const char *de) {
	switch (CurrentUiLang()) {
	case UiLang::Ru:
		return QString::fromUtf8(ru ? ru : (en ? en : ""));
	case UiLang::De:
		return QString::fromUtf8(de ? de : (en ? en : ""));
	case UiLang::En:
	default:
		return QString::fromUtf8(en ? en : "");
	}
}

QString TrQ(
		const QString &en,
		const QString &ru,
		const QString &de) {
	switch (CurrentUiLang()) {
	case UiLang::Ru:
		return ru.isEmpty() ? en : ru;
	case UiLang::De:
		return de.isEmpty() ? en : de;
	case UiLang::En:
	default:
		return en;
	}
}

#if defined(SPARK_DESKTOP_BUILD)
rpl::producer<> UiLangChanged() {
	return rpl::merge(
		Lang::GetInstance().idChanges() | rpl::to_empty,
		Lang::GetInstance().updated());
}

rpl::producer<QString> TrValue(
		const char *en,
		const char *ru,
		const char *de) {
	const auto enStr = QString::fromUtf8(en ? en : "");
	const auto ruStr = QString::fromUtf8(ru ? ru : (en ? en : ""));
	const auto deStr = QString::fromUtf8(de ? de : (en ? en : ""));
	return rpl::single(rpl::empty)
		| rpl::then(UiLangChanged())
		| rpl::map([=] {
			return TrQ(enStr, ruStr, deStr);
		});
}
#endif // SPARK_DESKTOP_BUILD

} // namespace Spark
