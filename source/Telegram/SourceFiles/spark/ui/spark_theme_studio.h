// Spark Desktop - Per-Element UI Palette Overrides & Whole-App Image/GIF Wallpaper Studio.
#pragma once

#include "spark/spark_fwd.h"

#include <QtCore/QString>
#include <QtGui/QColor>

#include <rpl/producer.h>

#include <optional>

class QPainter;
class QRect;
class QWidget;

namespace Window {
class SessionController;
} // namespace Window

namespace Spark {

enum class UiElementColorRole : int {
	SidebarBg = 0,
	SidebarActiveBg = 1,
	HeaderBg = 2,
	ComposerBg = 3,
	IncomingBubbleBg = 4,
	OutgoingBubbleBg = 5,
	AccentColor = 6,
	PrimaryTextFg = 7,
};

class ThemeStudio final {
public:
	static void ensureInitialized();

	// ---- Per-element runtime palette color overrides ----------------------
	[[nodiscard]] static bool customColorsEnabled();
	static void setCustomColorsEnabled(bool value);

	[[nodiscard]] static std::optional<QColor> elementColor(
		UiElementColorRole role);
	static void setElementColor(
		UiElementColorRole role,
		std::optional<QColor> color);
	static void clearAllElementColors();

	// Re-applies active element color overrides into style::main_palette.
	// Safe to call inside Window::Theme reload hooks before NotifyPaletteChanged,
	// or with notifyNow = true for immediate live repaint across all windows.
	static void applyPaletteOverrides(bool notifyNow = false);

	// ---- Discord-style Whole-App Image / Animated GIF Wallpaper -----------
	[[nodiscard]] static bool wallpaperEnabled();
	static void setWallpaperEnabled(bool value);

	[[nodiscard]] static QString wallpaperPath();
	static void setWallpaperPath(const QString &path);

	[[nodiscard]] static int wallpaperDimPercent(); // 0..90
	static void setWallpaperDimPercent(int percent);

	[[nodiscard]] static int wallpaperBlurRadius(); // 0..30
	static void setWallpaperBlurRadius(int radius);

	[[nodiscard]] static int surfaceGlassOpacityPercent(); // 10..98
	static void setSurfaceGlassOpacityPercent(int percent);

	// Fast lock-free check for hot paintEvent paths.
	[[nodiscard]] static bool hasActiveWallpaper() noexcept;

#if defined(SPARK_DESKTOP_BUILD)
	// Paints the window-aligned wallpaper/GIF slice + glass tint behind `widget`.
	// Returns true if painted; false if no active wallpaper is ready.
	static bool paintBehindWidget(
		QPainter &p,
		const QWidget *widget,
		const QRect &clip,
		const QColor &baseTintColor,
		bool applySurfaceGlassTint = true);

	[[nodiscard]] static rpl::producer<> studioChanged();
#endif // SPARK_DESKTOP_BUILD
};

namespace Ui {

#if defined(SPARK_DESKTOP_BUILD)
void ShowThemeStudioBox(
	Window::SessionController *controller,
	QWidget *fallbackParent = nullptr);
#endif // SPARK_DESKTOP_BUILD

} // namespace Ui
} // namespace Spark
