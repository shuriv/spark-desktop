// Spark Desktop - Thin compatibility facade delegating to SurfaceTheme & WallpaperEngine.
#include "spark/ui/spark_theme_studio.h"

namespace Spark {

void ThemeStudio::ensureInitialized() {
	SurfaceTheme::ensureInitialized();
}

bool ThemeStudio::customColorsEnabled() {
	return SurfaceTheme::customColorsEnabled();
}

void ThemeStudio::setCustomColorsEnabled(bool value) {
	SurfaceTheme::setCustomColorsEnabled(value);
}

std::optional<QColor> ThemeStudio::elementColor(UiElementColorRole role) {
	return SurfaceTheme::elementColor(role);
}

void ThemeStudio::setElementColor(
		UiElementColorRole role,
		std::optional<QColor> color) {
	SurfaceTheme::setElementColor(role, std::move(color));
}

void ThemeStudio::clearAllElementColors() {
	SurfaceTheme::clearAllElementColors();
}

void ThemeStudio::applyPaletteOverrides(bool notifyNow) {
	SurfaceTheme::applyPaletteOverrides(notifyNow);
}

void ThemeStudio::resetToSafeTheme() {
	SurfaceTheme::resetToSafeTheme();
}

ComposerStyle ThemeStudio::composerStyle() {
	return SurfaceTheme::composerStyle();
}

void ThemeStudio::setComposerStyle(ComposerStyle style) {
	SurfaceTheme::setComposerStyle(style);
}

bool ThemeStudio::wallpaperEnabled() {
	return WallpaperEngine::enabled();
}

void ThemeStudio::setWallpaperEnabled(bool value) {
	(void)WallpaperEngine::setEnabled(value);
}

QString ThemeStudio::wallpaperPath() {
	return WallpaperEngine::path();
}

void ThemeStudio::setWallpaperPath(const QString &path) {
	if (path.trimmed().isEmpty()) {
		WallpaperEngine::clearWallpaper();
		return;
	}
	(void)WallpaperEngine::setPathValidated(path, false);
}

int ThemeStudio::wallpaperDimPercent() {
	return WallpaperEngine::dimPercent();
}

void ThemeStudio::setWallpaperDimPercent(int percent) {
	WallpaperEngine::setDimPercent(percent);
}

int ThemeStudio::wallpaperBlurRadius() {
	return WallpaperEngine::blurRadius();
}

void ThemeStudio::setWallpaperBlurRadius(int radius) {
	WallpaperEngine::setBlurRadius(radius);
}

int ThemeStudio::surfaceGlassOpacityPercent() {
	return SurfaceTheme::surfaceGlassOpacityPercent();
}

void ThemeStudio::setSurfaceGlassOpacityPercent(int percent) {
	SurfaceTheme::setSurfaceGlassOpacityPercent(percent);
}

int ThemeStudio::folderRailGlassOpacityPercent() {
	return SurfaceTheme::folderRailGlassOpacityPercent();
}

void ThemeStudio::setFolderRailGlassOpacityPercent(int percent) {
	SurfaceTheme::setFolderRailGlassOpacityPercent(percent);
}

int ThemeStudio::sidebarGlassOpacityPercent() {
	return SurfaceTheme::sidebarGlassOpacityPercent();
}

void ThemeStudio::setSidebarGlassOpacityPercent(int percent) {
	SurfaceTheme::setSidebarGlassOpacityPercent(percent);
}

int ThemeStudio::headerGlassOpacityPercent() {
	return SurfaceTheme::headerGlassOpacityPercent();
}

void ThemeStudio::setHeaderGlassOpacityPercent(int percent) {
	SurfaceTheme::setHeaderGlassOpacityPercent(percent);
}

int ThemeStudio::chatGlassOpacityPercent() {
	return SurfaceTheme::chatGlassOpacityPercent();
}

void ThemeStudio::setChatGlassOpacityPercent(int percent) {
	SurfaceTheme::setChatGlassOpacityPercent(percent);
}

int ThemeStudio::composerGlassOpacityPercent() {
	return SurfaceTheme::composerGlassOpacityPercent();
}

void ThemeStudio::setComposerGlassOpacityPercent(int percent) {
	SurfaceTheme::setComposerGlassOpacityPercent(percent);
}

bool ThemeStudio::hasActiveWallpaper() noexcept {
	return WallpaperEngine::hasActiveWallpaper();
}

bool ThemeStudio::paintBehindWidget(
		QPainter &p,
		const QWidget *widget,
		const QRect &clip,
		const QColor &baseTintColor,
		bool applySurfaceGlassTint,
		ThemeSurfaceKind surface) {
	return SurfaceTheme::paintBehindWidget(
		p,
		widget,
		clip,
		baseTintColor,
		applySurfaceGlassTint,
		surface);
}

#if defined(SPARK_DESKTOP_BUILD)
rpl::producer<> ThemeStudio::studioChanged() {
	return SurfaceTheme::changes();
}
#endif // SPARK_DESKTOP_BUILD

} // namespace Spark
