// Spark Desktop - Thin compatibility facade over SurfaceTheme, WallpaperEngine, and ThemeStudioUI.
#pragma once

#include "spark/spark_fwd.h"
#include "spark/theme/spark_surface_theme.h"
#include "spark/theme/spark_wallpaper_engine.h"
#include "spark/ui/spark_theme_studio_ui.h"

namespace Spark {

class ThemeStudio final {
public:
	static void ensureInitialized();

	// ---- Per-element runtime palette color overrides (12 semantic roles) ---
	[[nodiscard]] static bool customColorsEnabled();
	static void setCustomColorsEnabled(bool value);

	[[nodiscard]] static std::optional<QColor> elementColor(UiElementColorRole role);
	static void setElementColor(UiElementColorRole role, std::optional<QColor> color);
	static void clearAllElementColors();
	static void applyPaletteOverrides(bool notifyNow = false);
	static void resetToSafeTheme();

	// ---- Switchable composer geometry -------------------------------------
	[[nodiscard]] static ComposerStyle composerStyle();
	static void setComposerStyle(ComposerStyle style);

	// ---- Crash-safe Whole-App Image / GIF / Video Wallpaper ---------------
	[[nodiscard]] static bool wallpaperEnabled();
	static void setWallpaperEnabled(bool value);

	[[nodiscard]] static QString wallpaperPath();
	static void setWallpaperPath(const QString &path);

	[[nodiscard]] static int wallpaperDimPercent();
	static void setWallpaperDimPercent(int percent);

	[[nodiscard]] static int wallpaperBlurRadius();
	static void setWallpaperBlurRadius(int radius);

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

	[[nodiscard]] static bool hasActiveWallpaper() noexcept;

	static bool paintBehindWidget(
		QPainter &p,
		const QWidget *widget,
		const QRect &clip,
		const QColor &baseTintColor,
		bool applySurfaceGlassTint = true,
		ThemeSurfaceKind surface = ThemeSurfaceKind::Generic);

#if defined(SPARK_DESKTOP_BUILD)
	[[nodiscard]] static rpl::producer<> studioChanged();
#endif // SPARK_DESKTOP_BUILD
};

} // namespace Spark
