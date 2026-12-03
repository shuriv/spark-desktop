// Spark Desktop - Semantic 12-role UI palette & 5-layer glass opacity engine
// with switchable rounded composer style, WCAG contrast guard, and .sparktheme.json v3.
#pragma once

#include <QtCore/QByteArray>
#include <QtCore/QString>
#include <QtGui/QColor>
#include <QtGui/QImage>

#include <rpl/producer.h>

#include <array>
#include <optional>

class QPainter;
class QRect;
class QWidget;

namespace Spark {

// Preserves numeric ordinals 0..7 for backward compatibility with Spark 2.x configs.
enum class UiElementColorRole : int {
	SidebarBg = 0,
	SidebarActiveBg = 1,
	HeaderBg = 2,
	ComposerBg = 3,
	IncomingBubbleBg = 4,
	OutgoingBubbleBg = 5,
	AccentColor = 6,
	PrimaryTextFg = 7,
	// Added in (12-role semantic token graph
	FolderRailBg = 8,
	ElevatedSurfaceBg = 9,
	MutedSurfaceBg = 10,
	SecondaryTextFg = 11,
};

// Preserves numeric ordinals 0..3 for backward compatibility with upstream call sites.
enum class ThemeSurfaceKind : int {
	Generic = 0,
	Sidebar = 1,
	Header = 2,
	Chat = 3,
	FolderRail = 4,
	Composer = 5,
};

enum class ComposerStyle : int {
	FloatingPill = 0,
	DockedBar = 1,
};

struct ContrastWarning final {
	QString surfaceLabel;
	double ratio = 21.0;
};

class SurfaceTheme final {
public:
	static constexpr int kRoleCount = 12;
	static constexpr int kMinGlassOpacityPercent = 10;
	static constexpr int kMaxGlassOpacityPercent = 98;
	static constexpr double kMinReadableContrast = 4.5;

	static void ensureInitialized();
	static void reloadFromStore();

	// 12-role per-element palette overrides
	[[nodiscard]] static bool customColorsEnabled();
	static void setCustomColorsEnabled(bool value);

	[[nodiscard]] static std::optional<QColor> elementColor(UiElementColorRole role);
	static void setElementColor(UiElementColorRole role, std::optional<QColor> color);
	static void clearAllElementColors();

	// Live preview helpers (in-memory without writing settings.ini).
	static void previewElementColorLive(
		UiElementColorRole role,
		std::optional<QColor> color,
		bool customEnabled);
	static void commitElementColorState(
		UiElementColorRole role,
		std::optional<QColor> color,
		bool customEnabled);
	static void applyPaletteBatch(
		const std::array<std::optional<QColor>, kRoleCount> &colors,
		bool enableCustomColors);

	// Re-applies active overrides into style::main_palette (never mutates colors.palette).
	static void applyPaletteOverrides(bool notifyNow = false);

	// Telegram native accent colorizer sync (colors music player, emoji panel, etc.)
	static void applyTelegramAccentColor(const QColor &color);
	[[nodiscard]] static QColor currentTelegramAccentColor();
	[[nodiscard]] static bool systemAccentColorSupported();
	[[nodiscard]] static bool systemAccentColorEnabled();
	static void setSystemAccentColorEnabled(bool enabled);

	// 5 grouped glass opacity layers
	[[nodiscard]] static int surfaceGlassOpacityPercent();
	static void setSurfaceGlassOpacityPercent(int percent);

	[[nodiscard]] static int folderRailGlassOpacityPercent();
	static void setFolderRailGlassOpacityPercent(int percent);

	[[nodiscard]] static int sidebarGlassOpacityPercent();
	static void setSidebarGlassOpacityPercent(int percent);

	[[nodiscard]] static int headerGlassOpacityPercent();
	static void setHeaderGlassOpacityPercent(int percent);

	[[nodiscard]] static int chatGlassOpacityPercent();
	static void setChatGlassOpacityPercent(int percent);

	[[nodiscard]] static int composerGlassOpacityPercent();
	static void setComposerGlassOpacityPercent(int percent);

	// Switchable composer geometry
	[[nodiscard]] static ComposerStyle composerStyle();
	static void setComposerStyle(ComposerStyle style);

	// WCAG contrast guard & Safe Theme escape hatch
	[[nodiscard]] static double contrastRatio(const QColor &fg, const QColor &bg);
	[[nodiscard]] static QColor resolvedRoleColor(UiElementColorRole role);
	[[nodiscard]] static std::optional<ContrastWarning> checkReadabilityWarning();
	static void resetToSafeTheme();

	// Magic Palette extractor & .sparktheme.json v2/v3 serialization
	[[nodiscard]] static std::optional<std::array<std::optional<QColor>, kRoleCount>>
		extractMagicPalette(const QImage &src);
	[[nodiscard]] static QByteArray exportThemeToJsonBytes();
	[[nodiscard]] static bool importThemeFromJsonBytes(
		const QByteArray &bytes,
		QString *outMessage = nullptr);

	static bool paintBehindWidget(
		QPainter &p,
		const QWidget *widget,
		const QRect &clip,
		const QColor &baseTintColor,
		bool applySurfaceGlassTint = true,
		ThemeSurfaceKind surface = ThemeSurfaceKind::Generic);

#if defined(SPARK_DESKTOP_BUILD)
	static void notifyChanged();
	[[nodiscard]] static rpl::producer<> changes();
#endif // SPARK_DESKTOP_BUILD
};

} // namespace Spark
