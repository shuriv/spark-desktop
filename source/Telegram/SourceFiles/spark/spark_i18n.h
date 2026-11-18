// Spark Desktop - Lightweight reactive multi-language UI localization (EN / RU / DE).
// Follows Telegram Desktop's active application language automatically without
// touching upstream lang_auto.h (avoiding 600-TU full rebuilds).
#pragma once

#include <QtCore/QString>

#include <rpl/producer.h>

namespace Spark {

enum class UiLang : int {
	En = 0,
	Ru = 1,
	De = 2,
};

[[nodiscard]] UiLang CurrentUiLang();

[[nodiscard]] QString Tr(
	const char *en,
	const char *ru,
	const char *de);

[[nodiscard]] QString TrQ(
	const QString &en,
	const QString &ru,
	const QString &de);

#if defined(SPARK_DESKTOP_BUILD)
[[nodiscard]] rpl::producer<> UiLangChanged();

[[nodiscard]] rpl::producer<QString> TrValue(
	const char *en,
	const char *ru,
	const char *de);
#endif // SPARK_DESKTOP_BUILD

} // namespace Spark
