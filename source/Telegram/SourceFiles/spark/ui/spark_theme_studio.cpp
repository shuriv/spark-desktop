// Spark Desktop - Per-Element UI Palette Overrides & Whole-App Image/GIF Wallpaper Studio.
#include "spark/ui/spark_theme_studio.h"

#include "spark/spark_i18n.h"
#include "spark/spark_settings.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QDir>
#include <QtCore/QFileInfo>
#include <QtCore/QMutex>
#include <QtCore/QMutexLocker>
#include <QtCore/QPointer>
#include <QtCore/QSettings>
#include <QtCore/QThread>
#include <QtCore/QTimer>
#include <QtGui/QImage>
#include <QtGui/QImageReader>
#include <QtGui/QMovie>
#include <QtGui/QPainter>
#include <QtGui/QPainterPath>
#include <QtGui/QPixmap>
#include <QtWidgets/QWidget>

#include <rpl/rpl.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <deque>
#include <mutex>
#include <optional>
#include <unordered_map>
#include <utility>
#include <vector>

#if defined(SPARK_DESKTOP_BUILD)
#include "boxes/abstract_box.h"
#include "core/application.h"
#include "core/file_utilities.h"
#include "lang/lang_keys.h"
#include "mainwindow.h"
#include "settings/settings_common.h"
#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "styles/style_settings.h"
#include "styles/style_widgets.h"
#include "ui/effects/animations.h"
#include "ui/image/image_prepare.h"
#include "ui/layers/generic_box.h"
#include "ui/painter.h"
#include "ui/rp_widget.h"
#include "ui/style/style_core.h"
#include "ui/style/style_core_icon.h"
#include "ui/style/style_core_palette.h"
#include "ui/toast/toast.h"
#include "ui/vertical_list.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/color_editor.h"
#include "ui/widgets/continuous_sliders.h"
#include "ui/widgets/labels.h"
#include "ui/wrap/vertical_layout.h"
#include "window/window_controller.h"
#include "window/window_session_controller.h"
#endif // SPARK_DESKTOP_BUILD

namespace Spark {
namespace {

constexpr auto kSettingsGroup = "SparkDesktop";
constexpr auto kKeyCustomColorsEnabled = "Theme.CustomColorsEnabled";
constexpr auto kKeyColorPrefix = "Theme.Color.";
constexpr auto kKeyWallpaperEnabled = "Theme.WallpaperEnabled";
constexpr auto kKeyWallpaperPath = "Theme.WallpaperPath";
constexpr auto kKeyWallpaperDim = "Theme.WallpaperDim";
constexpr auto kKeyWallpaperBlur = "Theme.WallpaperBlur";
constexpr auto kKeySurfaceGlassOpacity = "Theme.SurfaceGlassOpacity";

constexpr int kDefaultDimPercent = 35;
constexpr int kDefaultBlurRadius = 0;
constexpr int kDefaultGlassOpacityPercent = 78;

constexpr int kMinDimPercent = 0;
constexpr int kMaxDimPercent = 90;
constexpr int kMinBlurRadius = 0;
constexpr int kMaxBlurRadius = 30;
constexpr int kMinGlassOpacityPercent = 10;
constexpr int kMaxGlassOpacityPercent = 98;

constexpr int kMaxCachedFrames = 90;
constexpr qint64 kMaxCacheBytes = qint64(192) * 1024 * 1024;
constexpr crl::time kGifMinFrameIntervalMs = 16;

constexpr int kRoleCount = 8;

[[nodiscard]] const char *RoleKeySuffix(UiElementColorRole role) {
	switch (role) {
	case UiElementColorRole::SidebarBg: return "SidebarBg";
	case UiElementColorRole::SidebarActiveBg: return "SidebarActiveBg";
	case UiElementColorRole::HeaderBg: return "HeaderBg";
	case UiElementColorRole::ComposerBg: return "ComposerBg";
	case UiElementColorRole::IncomingBubbleBg: return "IncomingBubbleBg";
	case UiElementColorRole::OutgoingBubbleBg: return "OutgoingBubbleBg";
	case UiElementColorRole::AccentColor: return "AccentColor";
	case UiElementColorRole::PrimaryTextFg: return "PrimaryTextFg";
	}
	return "SidebarBg";
}

[[nodiscard]] int RoleIndex(UiElementColorRole role) {
	const auto idx = static_cast<int>(role);
	return (idx >= 0 && idx < kRoleCount) ? idx : 0;
}

[[nodiscard]] UiElementColorRole RoleFromIndex(int index) {
	return static_cast<UiElementColorRole>(std::clamp(index, 0, kRoleCount - 1));
}

[[nodiscard]] QString SettingsFilePath() {
	if (!qEnvironmentVariable("SPARK_PROFILE_DIR").isEmpty()) {
		return SparkSettings::appDataDir() + QStringLiteral("/settings.ini");
	}
	return QSettings(
		QSettings::IniFormat,
		QSettings::UserScope,
		QStringLiteral("SparkDesktop"),
		QStringLiteral("Spark")).fileName();
}

[[nodiscard]] QString EncodeColor(const QColor &color) {
	return color.name(QColor::HexArgb);
}

[[nodiscard]] std::optional<QColor> DecodeColor(const QString &value) {
	const auto trimmed = value.trimmed();
	if (trimmed.isEmpty()) {
		return std::nullopt;
	}
	const auto parsed = QColor::fromString(trimmed);
	if (!parsed.isValid()) {
		return std::nullopt;
	}
	return parsed;
}

[[nodiscard]] bool IsMainGuiThread() {
	const auto *app = QCoreApplication::instance();
	return app && (QThread::currentThread() == app->thread());
}

#if defined(SPARK_DESKTOP_BUILD)

[[nodiscard]] QColor BlendColors(const QColor &a, const QColor &b, double t) {
	const auto clamped = std::clamp(t, 0.0, 1.0);
	const auto inv = 1.0 - clamped;
	return QColor(
		std::clamp(int(std::lround(a.red() * inv + b.red() * clamped)), 0, 255),
		std::clamp(int(std::lround(a.green() * inv + b.green() * clamped)), 0, 255),
		std::clamp(int(std::lround(a.blue() * inv + b.blue() * clamped)), 0, 255),
		a.alpha());
}

[[nodiscard]] QColor DeriveHoverColor(const QColor &base) {
	const auto dark = (base.lightnessF() < 0.5);
	return BlendColors(base, dark ? QColor(255, 255, 255) : QColor(0, 0, 0), dark ? 0.10 : 0.07);
}

[[nodiscard]] QColor DeriveRippleColor(const QColor &base) {
	const auto dark = (base.lightnessF() < 0.5);
	return BlendColors(base, dark ? QColor(255, 255, 255) : QColor(0, 0, 0), dark ? 0.16 : 0.12);
}

[[nodiscard]] QColor DeriveSelectedBubbleColor(const QColor &base) {
	const auto accent = st::windowBgActive->c;
	return BlendColors(base, accent, 0.18);
}

struct PaletteTarget final {
	UiElementColorRole role;
	const char *key;
	QColor (*readDefault)();
	QColor (*derive)(const QColor &);
};

QColor IdentityTransform(const QColor &c) {
	return c;
}

const std::array<PaletteTarget, 24> &PaletteTargets() {
	static const std::array<PaletteTarget, 24> kTargets = { {
		// SidebarBg
		{ UiElementColorRole::SidebarBg, "dialogsBg", []() -> QColor { return st::dialogsBg->c; }, &IdentityTransform },
		{ UiElementColorRole::SidebarBg, "dialogsBgOver", []() -> QColor { return st::dialogsBgOver->c; }, &DeriveHoverColor },
		// SidebarActiveBg
		{ UiElementColorRole::SidebarActiveBg, "dialogsBgActive", []() -> QColor { return st::dialogsBgActive->c; }, &IdentityTransform },
		{ UiElementColorRole::SidebarActiveBg, "dialogsRippleBgActive", []() -> QColor { return st::dialogsRippleBgActive->c; }, &DeriveRippleColor },
		// HeaderBg
		{ UiElementColorRole::HeaderBg, "topBarBg", []() -> QColor { return st::topBarBg->c; }, &IdentityTransform },
		{ UiElementColorRole::HeaderBg, "titleBg", []() -> QColor { return st::titleBg->c; }, &IdentityTransform },
		{ UiElementColorRole::HeaderBg, "titleBgActive", []() -> QColor { return st::titleBgActive->c; }, &IdentityTransform },
		{ UiElementColorRole::HeaderBg, "sideBarBg", []() -> QColor { return st::sideBarBg->c; }, &IdentityTransform },
		// ComposerBg
		{ UiElementColorRole::ComposerBg, "historyComposeAreaBg", []() -> QColor { return st::historyComposeAreaBg->c; }, &IdentityTransform },
		{ UiElementColorRole::ComposerBg, "historyReplyBg", []() -> QColor { return st::historyReplyBg->c; }, &IdentityTransform },
		// IncomingBubbleBg
		{ UiElementColorRole::IncomingBubbleBg, "msgInBg", []() -> QColor { return st::msgInBg->c; }, &IdentityTransform },
		{ UiElementColorRole::IncomingBubbleBg, "msgInBgSelected", []() -> QColor { return st::msgInBgSelected->c; }, &DeriveSelectedBubbleColor },
		// OutgoingBubbleBg
		{ UiElementColorRole::OutgoingBubbleBg, "msgOutBg", []() -> QColor { return st::msgOutBg->c; }, &IdentityTransform },
		{ UiElementColorRole::OutgoingBubbleBg, "msgOutBgSelected", []() -> QColor { return st::msgOutBgSelected->c; }, &DeriveSelectedBubbleColor },
		// AccentColor
		{ UiElementColorRole::AccentColor, "windowBgActive", []() -> QColor { return st::windowBgActive->c; }, &IdentityTransform },
		{ UiElementColorRole::AccentColor, "windowActiveTextFg", []() -> QColor { return st::windowActiveTextFg->c; }, &IdentityTransform },
		{ UiElementColorRole::AccentColor, "activeButtonBg", []() -> QColor { return st::activeButtonBg->c; }, &IdentityTransform },
		{ UiElementColorRole::AccentColor, "activeButtonBgOver", []() -> QColor { return st::activeButtonBgOver->c; }, &DeriveHoverColor },
		{ UiElementColorRole::AccentColor, "mediaviewPlaybackActive", []() -> QColor { return st::mediaviewPlaybackActive->c; }, &IdentityTransform },
		{ UiElementColorRole::AccentColor, "sliderBgActive", []() -> QColor { return st::sliderBgActive->c; }, &IdentityTransform },
		// PrimaryTextFg
		{ UiElementColorRole::PrimaryTextFg, "windowFg", []() -> QColor { return st::windowFg->c; }, &IdentityTransform },
		{ UiElementColorRole::PrimaryTextFg, "dialogsNameFg", []() -> QColor { return st::dialogsNameFg->c; }, &IdentityTransform },
		{ UiElementColorRole::PrimaryTextFg, "historyTextInFg", []() -> QColor { return st::historyTextInFg->c; }, &IdentityTransform },
		{ UiElementColorRole::PrimaryTextFg, "historyTextOutFg", []() -> QColor { return st::historyTextOutFg->c; }, &IdentityTransform },
	} };
	return kTargets;
}

[[nodiscard]] QColor CurrentRoleThemeColor(UiElementColorRole role) {
	switch (role) {
	case UiElementColorRole::SidebarBg: return st::dialogsBg->c;
	case UiElementColorRole::SidebarActiveBg: return st::dialogsBgActive->c;
	case UiElementColorRole::HeaderBg: return st::topBarBg->c;
	case UiElementColorRole::ComposerBg: return st::historyComposeAreaBg->c;
	case UiElementColorRole::IncomingBubbleBg: return st::msgInBg->c;
	case UiElementColorRole::OutgoingBubbleBg: return st::msgOutBg->c;
	case UiElementColorRole::AccentColor: return st::windowBgActive->c;
	case UiElementColorRole::PrimaryTextFg: return st::windowFg->c;
	}
	return st::windowBg->c;
}

struct FrameCacheKey final {
	int frameIndex = 0;
	int width = 0;
	int height = 0;
	int dprMilli = 1000;
	int blur = 0;
	int dim = 0;

	bool operator==(const FrameCacheKey &other) const = default;
};

struct FrameCacheEntry final {
	FrameCacheKey key;
	QPixmap pixmap;
	qint64 bytes = 0;
};

[[nodiscard]] QPixmap BuildProcessedPixmap(
		const QImage &sourceFrame,
		const QSize &logicalWinSize,
		qreal dpr,
		int blurRadius,
		int dimPercent) {
	if (sourceFrame.isNull() || logicalWinSize.isEmpty()) {
		return QPixmap();
	}
	const auto safeDpr = std::max(dpr, 1.0);
	const auto targetW = std::max(1, int(std::lround(logicalWinSize.width() * safeDpr)));
	const auto targetH = std::max(1, int(std::lround(logicalWinSize.height() * safeDpr)));
	const auto targetSize = QSize(targetW, targetH);

	const auto srcSize = sourceFrame.size();
	if (srcSize.isEmpty()) {
		return QPixmap();
	}

	const auto scaleX = targetW / double(srcSize.width());
	const auto scaleY = targetH / double(srcSize.height());
	const auto scale = std::max(scaleX, scaleY);
	const auto scaledW = std::max(targetW, int(std::ceil(srcSize.width() * scale)));
	const auto scaledH = std::max(targetH, int(std::ceil(srcSize.height() * scale)));

	QImage working = sourceFrame.scaled(
		QSize(scaledW, scaledH),
		Qt::IgnoreAspectRatio,
		Qt::SmoothTransformation);
	if (working.size() != targetSize) {
		const auto x = std::max(0, (working.width() - targetW) / 2);
		const auto y = std::max(0, (working.height() - targetH) / 2);
		working = working.copy(QRect(QPoint(x, y), targetSize));
	}

	if (working.hasAlphaChannel()) {
		QImage opaque(targetSize, QImage::Format_RGB32);
		opaque.fill(Qt::black);
		QPainter cp(&opaque);
		cp.drawImage(0, 0, working);
		cp.end();
		working = std::move(opaque);
	} else if (working.format() != QImage::Format_RGB32
		&& working.format() != QImage::Format_ARGB32_Premultiplied) {
		working = std::move(working).convertToFormat(QImage::Format_RGB32);
	}

	if (blurRadius > 0) {
		const auto downscale = (blurRadius >= 12) ? 4 : 2;
		const auto smallW = std::max(16, targetW / downscale);
		const auto smallH = std::max(16, targetH / downscale);
		const auto smallRadius = std::max(
			1,
			int(std::lround((blurRadius * safeDpr) / downscale)));
		auto small = working.scaled(
			QSize(smallW, smallH),
			Qt::IgnoreAspectRatio,
			Qt::SmoothTransformation);
		if (small.format() != QImage::Format_ARGB32_Premultiplied) {
			small = std::move(small).convertToFormat(
				QImage::Format_ARGB32_Premultiplied);
		}
		auto blurred = Images::BlurLargeImage(std::move(small), smallRadius);
		working = std::move(blurred).scaled(
			targetSize,
			Qt::IgnoreAspectRatio,
			Qt::SmoothTransformation);
	}

	if (dimPercent > 0) {
		const auto alpha = std::clamp(dimPercent * 255 / 100, 0, 255);
		if (alpha > 0) {
			QPainter p(&working);
			p.fillRect(working.rect(), QColor(0, 0, 0, alpha));
			p.end();
		}
	}

	auto pixmap = QPixmap::fromImage(std::move(working));
	pixmap.setDevicePixelRatio(safeDpr);
	return pixmap;
}

void UpdateAllWindows() {
	if (!IsMainGuiThread() || !Core::IsAppLaunched()) {
		return;
	}
	Core::App().enumerateWindows([](not_null<Window::Controller*> window) {
		const auto widget = window->widget();
		if (const auto body = widget->bodyWidget()) {
			body->update();
		}
		widget->update();
	});
}

#endif // SPARK_DESKTOP_BUILD

struct StudioState final {
	std::mutex mutex;
	QSettings store;
	bool initialized = false;

	bool customColorsEnabled = false;
	std::array<std::optional<QColor>, kRoleCount> roleColors;

	bool wallpaperEnabled = false;
	QString wallpaperPath;
	int wallpaperDimPercent = kDefaultDimPercent;
	int wallpaperBlurRadius = kDefaultBlurRadius;
	int surfaceGlassOpacityPercent = kDefaultGlassOpacityPercent;

	std::atomic<bool> hasActiveWallpaperFlag{ false };
	std::atomic<bool> streamerModeFlag{ false };

#if defined(SPARK_DESKTOP_BUILD)
	std::array<std::optional<QColor>, 24> baselineColors;
	std::array<std::optional<QColor>, 24> lastAppliedColors;

	QString loadedMediaPath;
	QImage staticImage;
	std::unique_ptr<QMovie> movie;
	std::unique_ptr<QTimer> gifThrottleTimer;
	crl::time lastGifRepaintMs = 0;
	bool gifRepaintPending = false;
	bool isAnimated = false;

	std::deque<FrameCacheEntry> frameCache;
	qint64 frameCacheBytes = 0;
	QSize lastCacheWinSize;
	int lastCacheDprMilli = 1000;
	int lastCacheBlur = -1;
	int lastCacheDim = -1;

	rpl::event_stream<> studioChanges;
	rpl::lifetime settingsLifetime;
#endif // SPARK_DESKTOP_BUILD

	StudioState()
	: store(SettingsFilePath(), QSettings::IniFormat) {
		store.beginGroup(QString::fromUtf8(kSettingsGroup));
	}
};

StudioState &State() {
	static StudioState instance;
	return instance;
}

#if defined(SPARK_DESKTOP_BUILD)

void ClearFrameCacheLocked(StudioState &s) {
	s.frameCache.clear();
	s.frameCacheBytes = 0;
}

void UpdateActiveFlagLocked(StudioState &s) {
	const auto mediaReady = s.isAnimated
		? (s.movie && s.movie->isValid())
		: !s.staticImage.isNull();
	s.hasActiveWallpaperFlag.store(
		s.wallpaperEnabled && mediaReady,
		std::memory_order_release);
}

void SyncMoviePlaybackLocked(StudioState &s) {
	if (!s.movie) {
		return;
	}
	const auto shouldPlay = s.wallpaperEnabled
		&& !s.streamerModeFlag.load(std::memory_order_acquire)
		&& (s.movie->frameCount() != 1);
	if (shouldPlay) {
		if (s.movie->state() == QMovie::NotRunning) {
			s.movie->start();
		} else if (s.movie->state() == QMovie::Paused) {
			s.movie->setPaused(false);
		}
	} else {
		if (s.movie->state() == QMovie::Running) {
			s.movie->setPaused(true);
		}
	}
}

void NotifyStudioChanged() {
	if (!IsMainGuiThread()) {
		crl::on_main([] {
			NotifyStudioChanged();
		});
		return;
	}
	State().studioChanges.fire({});
	UpdateAllWindows();
}

void ReloadWallpaperMediaMain() {
	if (!IsMainGuiThread()) {
		crl::on_main([] {
			ReloadWallpaperMediaMain();
		});
		return;
	}

	auto &s = State();
	QString targetPath;
	bool enabled = false;
	{
		std::lock_guard lock(s.mutex);
		enabled = s.wallpaperEnabled;
		targetPath = s.wallpaperPath;
		if (!enabled || targetPath.isEmpty()) {
			s.loadedMediaPath.clear();
			s.staticImage = QImage();
			if (s.movie) {
				s.movie->stop();
				s.movie.reset();
			}
			if (s.gifThrottleTimer) {
				s.gifThrottleTimer->stop();
			}
			s.gifRepaintPending = false;
			s.isAnimated = false;
			ClearFrameCacheLocked(s);
			UpdateActiveFlagLocked(s);
			return;
		}
		if (s.loadedMediaPath == targetPath
			&& ((s.isAnimated && s.movie && s.movie->isValid())
				|| (!s.isAnimated && !s.staticImage.isNull()))) {
			SyncMoviePlaybackLocked(s);
			UpdateActiveFlagLocked(s);
			return;
		}
	}

	QImage loadedStatic;
	std::unique_ptr<QMovie> loadedMovie;
	bool animated = false;

	if (QFileInfo::exists(targetPath)) {
		QImageReader reader(targetPath);
		reader.setAutoTransform(true);
		const auto format = reader.format().toLower();
		const auto looksAnimated = (format == "gif")
			|| (reader.supportsAnimation() && reader.imageCount() > 1)
			|| targetPath.endsWith(QStringLiteral(".gif"), Qt::CaseInsensitive);

		if (looksAnimated) {
			auto movie = std::make_unique<QMovie>(targetPath);
			movie->setCacheMode(QMovie::CacheNone);
			if (movie->isValid()) {
				const auto count = movie->frameCount();
				if (count == 1) {
					movie->jumpToFrame(0);
					loadedStatic = movie->currentImage();
				} else {
					animated = true;
					loadedMovie = std::move(movie);
				}
			}
		}

		if (!animated && loadedStatic.isNull()) {
			loadedStatic = reader.read();
		}
	}

	{
		std::lock_guard lock(s.mutex);
		if (s.wallpaperPath != targetPath || !s.wallpaperEnabled) {
			return;
		}
		ClearFrameCacheLocked(s);
		if (s.movie) {
			s.movie->stop();
			s.movie.reset();
		}
		if (s.gifThrottleTimer) {
			s.gifThrottleTimer->stop();
		}
		s.gifRepaintPending = false;
		s.loadedMediaPath = targetPath;
		s.isAnimated = animated;

		if (animated && loadedMovie) {
			s.staticImage = QImage();
			s.movie = std::move(loadedMovie);

			if (!s.gifThrottleTimer) {
				s.gifThrottleTimer = std::make_unique<QTimer>();
				s.gifThrottleTimer->setSingleShot(true);
				QObject::connect(
					s.gifThrottleTimer.get(),
					&QTimer::timeout,
					[] {
						auto &st = State();
						{
							std::lock_guard lk(st.mutex);
							st.gifRepaintPending = false;
							st.lastGifRepaintMs = crl::now();
						}
						State().studioChanges.fire({});
						UpdateAllWindows();
					});
			}

			QObject::connect(
				s.movie.get(),
				&QMovie::frameChanged,
				[](int) {
					auto &st = State();
					const auto now = crl::now();
					bool repaintNow = false;
					{
						std::lock_guard lk(st.mutex);
						if (!st.wallpaperEnabled
							|| st.streamerModeFlag.load(std::memory_order_acquire)) {
							return;
						}
						if (now - st.lastGifRepaintMs >= kGifMinFrameIntervalMs) {
							st.lastGifRepaintMs = now;
							st.gifRepaintPending = false;
							if (st.gifThrottleTimer) {
								st.gifThrottleTimer->stop();
							}
							repaintNow = true;
						} else if (st.gifThrottleTimer && !st.gifRepaintPending) {
							st.gifRepaintPending = true;
							const auto remaining = std::max<int>(
								1,
								int(kGifMinFrameIntervalMs - (now - st.lastGifRepaintMs)));
							st.gifThrottleTimer->start(remaining);
						}
					}
					if (repaintNow) {
						State().studioChanges.fire({});
						UpdateAllWindows();
					}
				});

			s.movie->start();
			s.movie->jumpToFrame(0);
			SyncMoviePlaybackLocked(s);
		} else {
			if (!loadedStatic.isNull()
				&& (loadedStatic.width() > 3840 || loadedStatic.height() > 2160)) {
				loadedStatic = loadedStatic.scaled(
					QSize(3840, 2160),
					Qt::KeepAspectRatio,
					Qt::SmoothTransformation);
			}
			s.staticImage = std::move(loadedStatic);
		}

		UpdateActiveFlagLocked(s);
	}
}

[[nodiscard]] QPixmap AcquireWindowWallpaperPixmap(
		const QSize &logicalWinSize,
		qreal dpr) {
	auto &s = State();
	std::lock_guard lock(s.mutex);

	if (!s.wallpaperEnabled || logicalWinSize.isEmpty()) {
		return QPixmap();
	}

	const auto blur = s.wallpaperBlurRadius;
	const auto dim = s.wallpaperDimPercent;
	const auto dprMilli = std::max(1000, int(std::lround(dpr * 1000.0)));

	if (s.lastCacheWinSize != logicalWinSize
		|| s.lastCacheDprMilli != dprMilli
		|| s.lastCacheBlur != blur
		|| s.lastCacheDim != dim) {
		ClearFrameCacheLocked(s);
		s.lastCacheWinSize = logicalWinSize;
		s.lastCacheDprMilli = dprMilli;
		s.lastCacheBlur = blur;
		s.lastCacheDim = dim;
	}

	int frameIdx = 0;
	if (s.isAnimated) {
		if (!s.movie || !s.movie->isValid()) {
			return QPixmap();
		}
		frameIdx = std::max(0, s.movie->currentFrameNumber());
	} else if (s.staticImage.isNull()) {
		return QPixmap();
	}

	const FrameCacheKey key{
		frameIdx,
		logicalWinSize.width(),
		logicalWinSize.height(),
		dprMilli,
		blur,
		dim,
	};

	for (auto it = s.frameCache.begin(); it != s.frameCache.end(); ++it) {
		if (it->key == key) {
			if (it != s.frameCache.begin()) {
				auto found = std::move(*it);
				s.frameCache.erase(it);
				s.frameCache.push_front(std::move(found));
			}
			return s.frameCache.front().pixmap;
		}
	}

	QImage srcFrame = s.isAnimated ? s.movie->currentImage() : s.staticImage;
	if (srcFrame.isNull()) {
		return QPixmap();
	}

	QPixmap processed = BuildProcessedPixmap(
		srcFrame,
		logicalWinSize,
		dpr,
		blur,
		dim);
	if (processed.isNull()) {
		return QPixmap();
	}

	const auto bytes = qint64(processed.width())
		* qint64(processed.height())
		* 4;
	const auto maxAllowedFrames = std::clamp(
		int(kMaxCacheBytes / std::max<qint64>(1, bytes)),
		1,
		kMaxCachedFrames);

	while (!s.frameCache.empty()
		&& (int(s.frameCache.size()) >= maxAllowedFrames
			|| s.frameCacheBytes + bytes > kMaxCacheBytes)) {
		s.frameCacheBytes -= s.frameCache.back().bytes;
		s.frameCache.pop_back();
	}

	s.frameCache.push_front(FrameCacheEntry{
		key,
		processed,
		bytes,
	});
	s.frameCacheBytes += bytes;
	return processed;
}

#endif // SPARK_DESKTOP_BUILD

} // namespace

void ThemeStudio::ensureInitialized() {
	auto &s = State();
	bool shouldSubscribe = false;
	bool shouldLoadMedia = false;
	{
		std::lock_guard lock(s.mutex);
		if (s.initialized) {
			return;
		}
		s.initialized = true;

		s.customColorsEnabled = s.store.value(
			QString::fromUtf8(kKeyCustomColorsEnabled),
			false).toBool();
		for (auto i = 0; i < kRoleCount; ++i) {
			const auto role = RoleFromIndex(i);
			const auto key = QString::fromUtf8(kKeyColorPrefix)
				+ QString::fromUtf8(RoleKeySuffix(role));
			s.roleColors[i] = DecodeColor(s.store.value(key).toString());
		}

		s.wallpaperEnabled = s.store.value(
			QString::fromUtf8(kKeyWallpaperEnabled),
			false).toBool();
		s.wallpaperPath = s.store.value(
			QString::fromUtf8(kKeyWallpaperPath)).toString();
		s.wallpaperDimPercent = std::clamp(
			s.store.value(
				QString::fromUtf8(kKeyWallpaperDim),
				kDefaultDimPercent).toInt(),
			kMinDimPercent,
			kMaxDimPercent);
		s.wallpaperBlurRadius = std::clamp(
			s.store.value(
				QString::fromUtf8(kKeyWallpaperBlur),
				kDefaultBlurRadius).toInt(),
			kMinBlurRadius,
			kMaxBlurRadius);
		s.surfaceGlassOpacityPercent = std::clamp(
			s.store.value(
				QString::fromUtf8(kKeySurfaceGlassOpacity),
				kDefaultGlassOpacityPercent).toInt(),
			kMinGlassOpacityPercent,
			kMaxGlassOpacityPercent);

		s.streamerModeFlag.store(
			SparkSettings::streamerMode(),
			std::memory_order_release);

		shouldSubscribe = true;
		shouldLoadMedia = s.wallpaperEnabled && !s.wallpaperPath.isEmpty();
	}

#if defined(SPARK_DESKTOP_BUILD)
	if (shouldSubscribe) {
		auto subscribe = [] {
			auto &st = State();
			SparkSettings::changes(
			) | rpl::filter([](const QString &key) {
				return (key == QStringLiteral("streamerMode"))
					|| (key == QStringLiteral("Power.BackupImported"));
			}) | rpl::on_next([](const QString &key) {
				auto &inner = State();
				if (key == QStringLiteral("streamerMode")) {
					const auto streamer = SparkSettings::streamerMode();
					inner.streamerModeFlag.store(
						streamer,
						std::memory_order_release);
					{
						std::lock_guard lock(inner.mutex);
						SyncMoviePlaybackLocked(inner);
					}
					NotifyStudioChanged();
				} else if (key == QStringLiteral("Power.BackupImported")) {
					{
						std::lock_guard lock(inner.mutex);
						inner.store.sync();
						inner.initialized = false;
					}
					ThemeStudio::ensureInitialized();
					ThemeStudio::applyPaletteOverrides(true);
					ReloadWallpaperMediaMain();
					NotifyStudioChanged();
				}
			}, st.settingsLifetime);
		};
		if (IsMainGuiThread()) {
			subscribe();
		} else {
			crl::on_main(std::move(subscribe));
		}
	}
	if (shouldLoadMedia) {
		ReloadWallpaperMediaMain();
	}
#else // SPARK_DESKTOP_BUILD
	Q_UNUSED(shouldSubscribe);
	Q_UNUSED(shouldLoadMedia);
#endif // SPARK_DESKTOP_BUILD
}

bool ThemeStudio::customColorsEnabled() {
	ensureInitialized();
	auto &s = State();
	std::lock_guard lock(s.mutex);
	return s.customColorsEnabled;
}

void ThemeStudio::setCustomColorsEnabled(bool value) {
	ensureInitialized();
	{
		auto &s = State();
		std::lock_guard lock(s.mutex);
		if (s.customColorsEnabled == value) {
			return;
		}
		s.customColorsEnabled = value;
		s.store.setValue(
			QString::fromUtf8(kKeyCustomColorsEnabled),
			value);
		s.store.sync();
	}
	applyPaletteOverrides(true);
#if defined(SPARK_DESKTOP_BUILD)
	NotifyStudioChanged();
#endif // SPARK_DESKTOP_BUILD
}

std::optional<QColor> ThemeStudio::elementColor(UiElementColorRole role) {
	ensureInitialized();
	auto &s = State();
	std::lock_guard lock(s.mutex);
	return s.roleColors[RoleIndex(role)];
}

void ThemeStudio::setElementColor(
		UiElementColorRole role,
		std::optional<QColor> color) {
	ensureInitialized();
	{
		auto &s = State();
		std::lock_guard lock(s.mutex);
		const auto idx = RoleIndex(role);
		if (s.roleColors[idx] == color) {
			return;
		}
		s.roleColors[idx] = color;
		const auto key = QString::fromUtf8(kKeyColorPrefix)
			+ QString::fromUtf8(RoleKeySuffix(role));
		if (color && color->isValid()) {
			s.store.setValue(key, EncodeColor(*color));
		} else {
			s.store.remove(key);
		}
		s.store.sync();
	}
	applyPaletteOverrides(true);
#if defined(SPARK_DESKTOP_BUILD)
	NotifyStudioChanged();
#endif // SPARK_DESKTOP_BUILD
}

void ThemeStudio::clearAllElementColors() {
	ensureInitialized();
	{
		auto &s = State();
		std::lock_guard lock(s.mutex);
		for (auto i = 0; i < kRoleCount; ++i) {
			s.roleColors[i] = std::nullopt;
			const auto key = QString::fromUtf8(kKeyColorPrefix)
				+ QString::fromUtf8(RoleKeySuffix(RoleFromIndex(i)));
			s.store.remove(key);
		}
		s.store.sync();
	}
	applyPaletteOverrides(true);
#if defined(SPARK_DESKTOP_BUILD)
	NotifyStudioChanged();
#endif // SPARK_DESKTOP_BUILD
}

void ThemeStudio::applyPaletteOverrides(bool notifyNow) {
	ensureInitialized();
#if defined(SPARK_DESKTOP_BUILD)
	if (!IsMainGuiThread()) {
		crl::on_main([notifyNow] {
			ThemeStudio::applyPaletteOverrides(notifyNow);
		});
		return;
	}

	auto &s = State();
	bool enabled = false;
	std::array<std::optional<QColor>, kRoleCount> colors;
	{
		std::lock_guard lock(s.mutex);
		enabled = s.customColorsEnabled;
		colors = s.roleColors;
	}

	const auto &targets = PaletteTargets();

	if (!notifyNow) {
		// Theme reload / init path: detect whether style::main_palette was
		// replaced with a fresh theme rather than an incremental adjustable-color
		// update where our previous overrides are still intact.
		auto themeReloaded = false;
		auto anyApplied = false;
		for (size_t i = 0; i < targets.size(); ++i) {
			if (!s.baselineColors[i].has_value()) {
				themeReloaded = true;
				break;
			}
			if (s.lastAppliedColors[i].has_value()) {
				anyApplied = true;
				if (targets[i].readDefault() != *s.lastAppliedColors[i]) {
					themeReloaded = true;
					break;
				}
			}
		}
		if (!anyApplied) {
			themeReloaded = true;
		}
		if (themeReloaded) {
			for (size_t i = 0; i < targets.size(); ++i) {
				s.baselineColors[i] = targets[i].readDefault();
				s.lastAppliedColors[i] = std::nullopt;
			}
		}
	} else {
		// Interactive edit / reset path: first restore clean theme baselines.
		auto hasAllBaselines = true;
		for (size_t i = 0; i < targets.size(); ++i) {
			if (!s.baselineColors[i].has_value()) {
				hasAllBaselines = false;
				break;
			}
		}
		if (!hasAllBaselines) {
			for (size_t i = 0; i < targets.size(); ++i) {
				s.baselineColors[i] = targets[i].readDefault();
			}
		} else {
			for (size_t i = 0; i < targets.size(); ++i) {
				const auto &base = *s.baselineColors[i];
				style::main_palette::setColor(
					QLatin1String(targets[i].key),
					uchar(base.red()),
					uchar(base.green()),
					uchar(base.blue()),
					uchar(base.alpha()));
			}
		}
		for (auto &entry : s.lastAppliedColors) {
			entry = std::nullopt;
		}
	}

	if (enabled) {
		for (size_t i = 0; i < targets.size(); ++i) {
			const auto &roleColor = colors[RoleIndex(targets[i].role)];
			if (!roleColor || !roleColor->isValid()) {
				continue;
			}
			const auto resolved = targets[i].derive(*roleColor);
			style::main_palette::setColor(
				QLatin1String(targets[i].key),
				uchar(resolved.red()),
				uchar(resolved.green()),
				uchar(resolved.blue()),
				uchar(resolved.alpha()));
			s.lastAppliedColors[i] = resolved;
		}
	}

	if (notifyNow) {
		style::internal::ResetIcons();
		style::NotifyPaletteChanged();
		UpdateAllWindows();
	}
#else // SPARK_DESKTOP_BUILD
	Q_UNUSED(notifyNow);
#endif // SPARK_DESKTOP_BUILD
}

bool ThemeStudio::wallpaperEnabled() {
	ensureInitialized();
	auto &s = State();
	std::lock_guard lock(s.mutex);
	return s.wallpaperEnabled;
}

void ThemeStudio::setWallpaperEnabled(bool value) {
	ensureInitialized();
	{
		auto &s = State();
		std::lock_guard lock(s.mutex);
		if (s.wallpaperEnabled == value) {
			return;
		}
		s.wallpaperEnabled = value;
		s.store.setValue(QString::fromUtf8(kKeyWallpaperEnabled), value);
		s.store.sync();
	}
#if defined(SPARK_DESKTOP_BUILD)
	ReloadWallpaperMediaMain();
	NotifyStudioChanged();
#endif // SPARK_DESKTOP_BUILD
}

QString ThemeStudio::wallpaperPath() {
	ensureInitialized();
	auto &s = State();
	std::lock_guard lock(s.mutex);
	return s.wallpaperPath;
}

void ThemeStudio::setWallpaperPath(const QString &path) {
	ensureInitialized();
	{
		auto &s = State();
		std::lock_guard lock(s.mutex);
		if (s.wallpaperPath == path) {
			return;
		}
		s.wallpaperPath = path;
		if (path.isEmpty()) {
			s.store.remove(QString::fromUtf8(kKeyWallpaperPath));
		} else {
			s.store.setValue(QString::fromUtf8(kKeyWallpaperPath), path);
		}
		s.store.sync();
	}
#if defined(SPARK_DESKTOP_BUILD)
	ReloadWallpaperMediaMain();
	NotifyStudioChanged();
#endif // SPARK_DESKTOP_BUILD
}

int ThemeStudio::wallpaperDimPercent() {
	ensureInitialized();
	auto &s = State();
	std::lock_guard lock(s.mutex);
	return s.wallpaperDimPercent;
}

void ThemeStudio::setWallpaperDimPercent(int percent) {
	ensureInitialized();
	const auto clamped = std::clamp(percent, kMinDimPercent, kMaxDimPercent);
	{
		auto &s = State();
		std::lock_guard lock(s.mutex);
		if (s.wallpaperDimPercent == clamped) {
			return;
		}
		s.wallpaperDimPercent = clamped;
		s.store.setValue(QString::fromUtf8(kKeyWallpaperDim), clamped);
		s.store.sync();
	}
#if defined(SPARK_DESKTOP_BUILD)
	NotifyStudioChanged();
#endif // SPARK_DESKTOP_BUILD
}

int ThemeStudio::wallpaperBlurRadius() {
	ensureInitialized();
	auto &s = State();
	std::lock_guard lock(s.mutex);
	return s.wallpaperBlurRadius;
}

void ThemeStudio::setWallpaperBlurRadius(int radius) {
	ensureInitialized();
	const auto clamped = std::clamp(radius, kMinBlurRadius, kMaxBlurRadius);
	{
		auto &s = State();
		std::lock_guard lock(s.mutex);
		if (s.wallpaperBlurRadius == clamped) {
			return;
		}
		s.wallpaperBlurRadius = clamped;
		s.store.setValue(QString::fromUtf8(kKeyWallpaperBlur), clamped);
		s.store.sync();
	}
#if defined(SPARK_DESKTOP_BUILD)
	NotifyStudioChanged();
#endif // SPARK_DESKTOP_BUILD
}

int ThemeStudio::surfaceGlassOpacityPercent() {
	ensureInitialized();
	auto &s = State();
	std::lock_guard lock(s.mutex);
	return s.surfaceGlassOpacityPercent;
}

void ThemeStudio::setSurfaceGlassOpacityPercent(int percent) {
	ensureInitialized();
	const auto clamped = std::clamp(
		percent,
		kMinGlassOpacityPercent,
		kMaxGlassOpacityPercent);
	{
		auto &s = State();
		std::lock_guard lock(s.mutex);
		if (s.surfaceGlassOpacityPercent == clamped) {
			return;
		}
		s.surfaceGlassOpacityPercent = clamped;
		s.store.setValue(QString::fromUtf8(kKeySurfaceGlassOpacity), clamped);
		s.store.sync();
	}
#if defined(SPARK_DESKTOP_BUILD)
	NotifyStudioChanged();
#endif // SPARK_DESKTOP_BUILD
}

bool ThemeStudio::hasActiveWallpaper() noexcept {
	const auto &s = State();
	return s.hasActiveWallpaperFlag.load(std::memory_order_acquire)
		&& !s.streamerModeFlag.load(std::memory_order_acquire);
}

#if defined(SPARK_DESKTOP_BUILD)

bool ThemeStudio::paintBehindWidget(
		QPainter &p,
		const QWidget *widget,
		const QRect &clip,
		const QColor &baseTintColor,
		bool applySurfaceGlassTint) {
	if (!hasActiveWallpaper()
		|| SparkSettings::streamerMode()
		|| !widget
		|| clip.isEmpty()) {
		return false;
	}
	const auto *topWin = widget->window();
	if (!topWin || topWin->size().isEmpty()) {
		return false;
	}

	const auto dpr = topWin->devicePixelRatioF();
	const auto pixmap = AcquireWindowWallpaperPixmap(topWin->size(), dpr);
	if (pixmap.isNull()) {
		return false;
	}

	const auto offset = widget->mapTo(topWin, QPoint(0, 0));
	const auto pixDpr = std::max(pixmap.devicePixelRatio(), 1.0);
	const auto srcRect = QRectF(
		(clip.x() + offset.x()) * pixDpr,
		(clip.y() + offset.y()) * pixDpr,
		clip.width() * pixDpr,
		clip.height() * pixDpr);

	p.drawPixmap(QRectF(clip), pixmap, srcRect);

	if (applySurfaceGlassTint) {
		const auto alpha = std::clamp(
			surfaceGlassOpacityPercent() * 255 / 100,
			0,
			255);
		if (alpha > 0) {
			p.fillRect(
				clip,
				QColor(
					baseTintColor.red(),
					baseTintColor.green(),
					baseTintColor.blue(),
					alpha));
		}
	}
	return true;
}

rpl::producer<> ThemeStudio::studioChanged() {
	ensureInitialized();
	return State().studioChanges.events();
}

namespace Ui {
namespace {

struct RoleDescriptor final {
	UiElementColorRole role;
	const char *en;
	const char *ru;
	const char *de;
};

constexpr std::array<RoleDescriptor, kRoleCount> kRoleDescriptors = { {
	{
		UiElementColorRole::SidebarBg,
		"Sidebar Background",
		"Фон списка чатов",
		"Seitenleiste (Hintergrund)",
	},
	{
		UiElementColorRole::SidebarActiveBg,
		"Active Chat Row",
		"Выбранный чат",
		"Aktiver Chat",
	},
	{
		UiElementColorRole::HeaderBg,
		"Top Header & Folder Rail",
		"Верхняя панель и папочная панель",
		"Kopf- & Ordnerleiste",
	},
	{
		UiElementColorRole::ComposerBg,
		"Message Composer",
		"Поле ввода сообщения",
		"Eingabefeld",
	},
	{
		UiElementColorRole::IncomingBubbleBg,
		"Incoming Bubble",
		"Входящее сообщение",
		"Eingehende Nachricht",
	},
	{
		UiElementColorRole::OutgoingBubbleBg,
		"Outgoing Bubble",
		"Исходящее сообщение",
		"Ausgehende Nachricht",
	},
	{
		UiElementColorRole::AccentColor,
		"Accent Color",
		"Акцентный цвет",
		"Akzentfarbe",
	},
	{
		UiElementColorRole::PrimaryTextFg,
		"Primary Text",
		"Основной текст",
		"Haupttext",
	},
} };

[[nodiscard]] rpl::producer<QString> RoleTitleValue(const RoleDescriptor &d) {
	return Spark::TrValue(d.en, d.ru, d.de);
}

[[nodiscard]] QString RoleTitleNow(const RoleDescriptor &d) {
	return Spark::Tr(d.en, d.ru, d.de);
}

void ShowStudioBox(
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

void ShowStudioToast(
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

void OpenRoleColorEditorBox(
		Window::SessionController *controller,
		QWidget *contextWidget,
		const RoleDescriptor &desc) {
	const auto role = desc.role;
	const auto currentCustom = ThemeStudio::elementColor(role);
	const auto initialColor = (currentCustom && currentCustom->isValid())
		? *currentCustom
		: CurrentRoleThemeColor(role);
	const auto title = RoleTitleNow(desc);

	ShowStudioBox(
		controller,
		contextWidget,
		Box([=](not_null<::Ui::GenericBox*> colorBox) {
			const auto editor = colorBox->addRow(object_ptr<ColorEditor>(
				colorBox,
				ColorEditor::Mode::RGBA,
				initialColor));

			const auto apply = [=] {
				ThemeStudio::setElementColor(role, editor->color());
				if (!ThemeStudio::customColorsEnabled()) {
					ThemeStudio::setCustomColorsEnabled(true);
				}
				colorBox->closeBox();
			};

			editor->submitRequests(
			) | rpl::on_next(apply, editor->lifetime());

			colorBox->setFocusCallback([=] {
				editor->setInnerFocus();
			});
			colorBox->setTitle(title);
			colorBox->setWidth(editor->width());

			colorBox->addButton(
				Spark::TrValue(
					"Apply Color",
					"Применить цвет",
					"Farbe anwenden"),
				apply);
			colorBox->addButton(tr::lng_cancel(), [=] {
				colorBox->closeBox();
			});
			colorBox->addLeftButton(
				Spark::TrValue(
					"Reset This Element",
					"Сбросить элемент",
					"Element zurücksetzen"),
				[=] {
					ThemeStudio::setElementColor(role, std::nullopt);
					colorBox->closeBox();
				});
		}));
}

void PaintCheckerboard(QPainter &p, const QRect &rect, int cell = 5) {
	p.save();
	p.setClipRect(rect, Qt::IntersectClip);
	for (auto y = rect.top(); y < rect.bottom(); y += cell) {
		for (auto x = rect.left(); x < rect.right(); x += cell) {
			const auto even = (((x - rect.left()) / cell)
				+ ((y - rect.top()) / cell)) % 2 == 0;
			p.fillRect(
				x,
				y,
				cell,
				cell,
				even ? QColor(215, 215, 215) : QColor(165, 165, 165));
		}
	}
	p.restore();
}

} // namespace

void ShowThemeStudioBox(
		Window::SessionController *controller,
		QWidget *fallbackParent) {
	ThemeStudio::ensureInitialized();

	ShowStudioBox(
		controller,
		fallbackParent,
		Box([=](not_null<::Ui::GenericBox*> box) {
			box->setTitle(Spark::TrValue(
				"Theme & Wallpaper Studio",
				"Студия тем и обоев",
				"Design- & Hintergrundstudio"));
			box->setWidth(st::boxWideWidth);
			box->addButton(tr::lng_close(), [=] {
				box->closeBox();
			});

			const auto container = box->verticalLayout();

			// ---- Section 1: Whole-App Wallpaper (Image / Animated GIF) ----
			::Ui::AddSubsectionTitle(
				container,
				Spark::TrValue(
					"Whole-App Wallpaper (Image / GIF)",
					"Общие обои приложения (Фото / GIF)",
					"App-weiter Hintergrund (Bild / GIF)"));

			{
				const auto wallpaperToggle = ::Settings::AddButtonWithIcon(
					container,
					Spark::TrValue(
						"Enable Whole-App Wallpaper",
						"Включить общие обои приложения",
						"App-weiten Hintergrund aktivieren"),
					st::settingsButton,
					{ &st::menuIconPalette });
				wallpaperToggle->toggleOn(
					rpl::single(ThemeStudio::wallpaperEnabled())
					| rpl::then(
						ThemeStudio::studioChanged(
						) | rpl::map([] {
							return ThemeStudio::wallpaperEnabled();
						}))
					| rpl::distinct_until_changed());
				wallpaperToggle->toggledChanges(
				) | rpl::filter([](bool v) {
					return v != ThemeStudio::wallpaperEnabled();
				}) | rpl::on_next([=](bool v) {
					if (v && ThemeStudio::wallpaperPath().isEmpty()) {
						ShowStudioToast(
							controller,
							container.get(),
							Spark::Tr(
								"Choose an image or animated GIF first.",
								"Сначала выберите изображение или GIF.",
								"Wählen Sie zuerst ein Bild oder ein animiertes GIF."));
					}
					ThemeStudio::setWallpaperEnabled(v);
				}, wallpaperToggle->lifetime());
			}

			// Live miniature preview widget
			{
				const auto previewWrap = container->add(
					object_ptr<::Ui::RpWidget>(container),
					st::boxRowPadding + QMargins(0, st::normalFont->height / 2, 0, st::normalFont->height / 2));
				previewWrap->resize(st::boxWideWidth, 136);
				previewWrap->setMinimumHeight(136);

				ThemeStudio::studioChanged(
				) | rpl::on_next([=] {
					previewWrap->update();
				}, previewWrap->lifetime());

				previewWrap->paintRequest(
				) | rpl::on_next([=](QRect clip) {
					Q_UNUSED(clip);
					Painter p(previewWrap);
					auto hq = PainterHighQualityEnabler(p);
					const auto bounds = previewWrap->rect();
					QPainterPath path;
					path.addRoundedRect(bounds, st::roundRadiusLarge, st::roundRadiusLarge);
					p.setClipPath(path);

					if (ThemeStudio::hasActiveWallpaper()) {
						const auto *topWin = previewWrap->window();
						const auto winSize = (topWin && !topWin->size().isEmpty())
							? topWin->size()
							: QSize(1280, 720);
						const auto dpr = previewWrap->devicePixelRatioF();
						const auto pix = AcquireWindowWallpaperPixmap(winSize, dpr);
						if (!pix.isNull()) {
							p.drawPixmap(bounds, pix, pix.rect());
						} else {
							p.fillRect(bounds, st::windowBg);
						}
					} else {
						p.fillRect(bounds, st::windowBgOver);
					}

					// Miniature Discord-style UI glass overlay mockup
					const auto glassAlpha = std::clamp(
						ThemeStudio::surfaceGlassOpacityPercent() * 255 / 100,
						0,
						255);
					const auto railRect = QRect(0, 0, 28, bounds.height());
					const auto sidebarRect = QRect(28, 0, 108, bounds.height());
					const auto headerRect = QRect(136, 0, bounds.width() - 136, 26);

					const auto railCol = st::sideBarBg->c;
					p.fillRect(
						railRect,
						QColor(railCol.red(), railCol.green(), railCol.blue(), glassAlpha));
					const auto sideCol = st::dialogsBg->c;
					p.fillRect(
						sidebarRect,
						QColor(sideCol.red(), sideCol.green(), sideCol.blue(), glassAlpha));
					const auto hdrCol = st::topBarBg->c;
					p.fillRect(
						headerRect,
						QColor(hdrCol.red(), hdrCol.green(), hdrCol.blue(), glassAlpha));

					// Mini active chat row + bubbles
					p.setPen(Qt::NoPen);
					p.setBrush(st::dialogsBgActive);
					p.drawRoundedRect(QRect(34, 34, 96, 20), 4, 4);

					p.setBrush(st::msgInBg);
					p.drawRoundedRect(QRect(148, 42, 118, 22), 7, 7);

					p.setBrush(st::msgOutBg);
					p.drawRoundedRect(QRect(bounds.width() - 126, 72, 114, 22), 7, 7);

					// Mini composer bar
					const auto compCol = st::historyComposeAreaBg->c;
					p.fillRect(
						QRect(136, bounds.height() - 26, bounds.width() - 136, 26),
						QColor(compCol.red(), compCol.green(), compCol.blue(), glassAlpha));

					if (!ThemeStudio::hasActiveWallpaper()) {
						p.setPen(st::windowSubTextFg);
						p.setFont(st::normalFont);
						const auto msg = ThemeStudio::wallpaperPath().isEmpty()
							? Spark::Tr(
								"No image or GIF selected",
								"Изображение или GIF не выбраны",
								"Kein Bild oder GIF ausgewählt")
							: Spark::Tr(
								"Wallpaper disabled (toggle above to preview)",
								"Обои отключены (включите выше)",
								"Hintergrund deaktiviert (oben aktivieren)");
						p.drawText(
							QRect(136, 26, bounds.width() - 136, bounds.height() - 52),
							Qt::AlignCenter | Qt::TextWordWrap,
							msg);
					}

					p.setClipping(false);
					p.setPen(QPen(st::windowShadowFg->c, 1));
					p.setBrush(Qt::NoBrush);
					p.drawRoundedRect(
						QRectF(bounds).adjusted(0.5, 0.5, -0.5, -0.5),
						st::roundRadiusLarge,
						st::roundRadiusLarge);
				}, previewWrap->lifetime());
			}

			// File path status + choose / clear buttons
			{
				const auto pathLabel = ::Settings::AddButtonWithLabel(
					container,
					Spark::TrValue(
						"Choose Image or Animated GIF...",
						"Выбрать изображение или GIF...",
						"Bild oder animiertes GIF wählen..."),
					rpl::single(ThemeStudio::wallpaperPath())
					| rpl::then(
						ThemeStudio::studioChanged(
						) | rpl::map([] {
							return ThemeStudio::wallpaperPath();
						}))
					| rpl::map([](const QString &p) {
						if (p.isEmpty()) {
							return Spark::Tr("None", "Нет", "Keine");
						}
						return QFileInfo(p).fileName();
					}),
					st::settingsButton,
					{ &st::menuIconPhoto });
				pathLabel->setClickedCallback([=] {
					::FileDialog::GetOpenPath(
						QPointer<QWidget>(container.get()),
						Spark::Tr(
							"Choose Whole-App Wallpaper (Image or GIF)",
							"Выберите обои приложения (Изображение или GIF)",
							"App-Hintergrund wählen (Bild oder GIF)"),
						Spark::Tr(
							"Images & Animated GIFs (*.png *.jpg *.jpeg *.webp *.bmp *.gif);;All Files (*.*)",
							"Изображения и GIF (*.png *.jpg *.jpeg *.webp *.bmp *.gif);;Все файлы (*.*)",
							"Bilder & animierte GIFs (*.png *.jpg *.jpeg *.webp *.bmp *.gif);;Alle Dateien (*.*)"),
						crl::guard(container.get(), [=](::FileDialog::OpenResult &&result) {
							if (result.paths.isEmpty() || result.paths.front().isEmpty()) {
								return;
							}
							const auto chosen = result.paths.front();
							ThemeStudio::setWallpaperPath(chosen);
							ThemeStudio::setWallpaperEnabled(true);
						}));
				});

				::Settings::AddButtonWithIcon(
					container,
					Spark::TrValue(
						"Clear Wallpaper",
						"Очистить обои",
						"Hintergrund entfernen"),
					st::settingsButtonLight,
					{ &st::menuIconDelete }
				)->setClickedCallback([] {
					ThemeStudio::setWallpaperEnabled(false);
					ThemeStudio::setWallpaperPath(QString());
				});
			}

			// Wallpaper sliders: Dimming, Blur, Surface Glass Opacity
			const auto addPercentSlider = [&](
					rpl::producer<QString> titleProducer,
					int minVal,
					int maxVal,
					const QString &unitSuffix,
					Fn<int()> read,
					Fn<void(int)> write) {
				container->add(
					object_ptr<::Ui::FlatLabel>(
						container,
						std::move(titleProducer),
						st::settingsExperimentalTitle),
					st::settingsExperimentalTitlePadding);

				auto sliderWithLabel = ::Settings::MakeSliderWithLabel(
					container,
					st::settingsScale,
					st::settingsScaleLabel,
					st::normalFont->spacew * 2,
					st::settingsScaleLabel.style.font->width(u"100%"_q + unitSuffix),
					true);
				container->add(
					std::move(sliderWithLabel.widget),
					st::settingsBigScalePadding);
				const auto slider = sliderWithLabel.slider;
				const auto label = sliderWithLabel.label;
				const auto count = (maxVal - minVal) + 1;
				const auto initial = std::clamp(read(), minVal, maxVal);
				label->setText(u"%1%2"_q.arg(initial).arg(unitSuffix));

				slider->setPseudoDiscrete(
					count,
					[minVal](int index) { return minVal + index; },
					initial,
					[=](int v) {
						label->setText(u"%1%2"_q.arg(v).arg(unitSuffix));
						write(v);
					},
					[=](int v) {
						label->setText(u"%1%2"_q.arg(v).arg(unitSuffix));
						write(v);
					});

				ThemeStudio::studioChanged(
				) | rpl::on_next([=] {
					if (slider->isChanging()) {
						return;
					}
					const auto current = std::clamp(read(), minVal, maxVal);
					label->setText(u"%1%2"_q.arg(current).arg(unitSuffix));
					slider->setValue((current - minVal) / float64(count - 1));
				}, slider->lifetime());
			};

			addPercentSlider(
				Spark::TrValue(
					"Wallpaper Dimming",
					"Затемнение обоев",
					"Hintergrund-Abdunklung"),
				kMinDimPercent,
				kMaxDimPercent,
				QStringLiteral("%"),
				[] { return ThemeStudio::wallpaperDimPercent(); },
				[](int v) { ThemeStudio::setWallpaperDimPercent(v); });

			addPercentSlider(
				Spark::TrValue(
					"Backdrop Blur Radius",
					"Размытие фона",
					"Hintergrund-Unschärfe"),
				kMinBlurRadius,
				kMaxBlurRadius,
				QStringLiteral(" px"),
				[] { return ThemeStudio::wallpaperBlurRadius(); },
				[](int v) { ThemeStudio::setWallpaperBlurRadius(v); });

			addPercentSlider(
				Spark::TrValue(
					"UI Surface Glass Opacity",
					"Плотность стекла панелей",
					"Glas-Deckkraft der UI-Flächen"),
				kMinGlassOpacityPercent,
				kMaxGlassOpacityPercent,
				QStringLiteral("%"),
				[] { return ThemeStudio::surfaceGlassOpacityPercent(); },
				[](int v) { ThemeStudio::setSurfaceGlassOpacityPercent(v); });

			// ---- Section 2: Per-Element UI Colors ----
			::Ui::AddSkip(container);
			::Ui::AddDivider(container);
			::Ui::AddSkip(container);

			::Ui::AddSubsectionTitle(
				container,
				Spark::TrValue(
					"Per-Element UI Colors",
					"Цвета элементов интерфейса",
					"UI-Elementfarben"));

			{
				const auto colorsToggle = ::Settings::AddButtonWithIcon(
					container,
					Spark::TrValue(
						"Enable Custom Element Colors",
						"Включить пользовательские цвета",
						"Benutzerdefinierte Farben aktivieren"),
					st::settingsButton,
					{ &st::menuIconCustomize });
				colorsToggle->toggleOn(
					rpl::single(ThemeStudio::customColorsEnabled())
					| rpl::then(
						ThemeStudio::studioChanged(
						) | rpl::map([] {
							return ThemeStudio::customColorsEnabled();
						}))
					| rpl::distinct_until_changed());
				colorsToggle->toggledChanges(
				) | rpl::filter([](bool v) {
					return v != ThemeStudio::customColorsEnabled();
				}) | rpl::on_next([](bool v) {
					ThemeStudio::setCustomColorsEnabled(v);
				}, colorsToggle->lifetime());
			}

			for (const auto &desc : kRoleDescriptors) {
				const auto button = ::Settings::AddButtonWithIcon(
					container,
					RoleTitleValue(desc),
					st::settingsButton,
					{ &st::menuIconCustomize });

				const auto swatch = ::Ui::CreateChild<::Ui::RpWidget>(button.get());
				swatch->setAttribute(Qt::WA_TransparentForMouseEvents);
				swatch->resize(132, 28);

				button->sizeValue(
				) | rpl::on_next([=](QSize sz) {
					swatch->move(
						sz.width() - swatch->width() - st::boxRowPadding.right(),
						(sz.height() - swatch->height()) / 2);
				}, swatch->lifetime());

				ThemeStudio::studioChanged(
				) | rpl::on_next([=] {
					swatch->update();
				}, swatch->lifetime());

				const auto role = desc.role;
				swatch->paintRequest(
				) | rpl::on_next([=](QRect) {
					Painter p(swatch);
					auto hq = PainterHighQualityEnabler(p);

					const auto custom = ThemeStudio::elementColor(role);
					const auto active = custom && custom->isValid();
					const auto color = active
						? *custom
						: CurrentRoleThemeColor(role);

					const auto circleSize = 20;
					const auto circleRect = QRect(
						swatch->width() - circleSize,
						(swatch->height() - circleSize) / 2,
						circleSize,
						circleSize);

					const auto hex = (color.alpha() < 255)
						? color.name(QColor::HexArgb).toUpper()
						: color.name(QColor::HexRgb).toUpper();
					p.setFont(st::normalFont);
					p.setPen(active ? st::windowActiveTextFg : st::windowSubTextFg);
					p.drawText(
						QRect(0, 0, circleRect.left() - 8, swatch->height()),
						Qt::AlignRight | Qt::AlignVCenter,
						hex);

					QPainterPath circlePath;
					circlePath.addEllipse(circleRect);
					p.save();
					p.setClipPath(circlePath);
					if (color.alpha() < 255) {
						PaintCheckerboard(p, circleRect, 5);
					}
					p.fillRect(circleRect, color);
					p.restore();

					p.setPen(QPen(
						active ? st::windowActiveTextFg->c : st::windowShadowFg->c,
						active ? 1.5 : 1.0));
					p.setBrush(Qt::NoBrush);
					p.drawEllipse(QRectF(circleRect).adjusted(0.5, 0.5, -0.5, -0.5));
				}, swatch->lifetime());

				button->setClickedCallback([=, d = desc] {
					OpenRoleColorEditorBox(controller, container.get(), d);
				});
			}

			::Ui::AddSkip(container);
			::Settings::AddButtonWithIcon(
				container,
				Spark::TrValue(
					"Reset All Custom Colors",
					"Сбросить все цвета",
					"Alle benutzerdefinierten Farben zurücksetzen"),
				st::settingsButtonLight,
				{ &st::menuIconRestore }
			)->setClickedCallback([] {
				ThemeStudio::clearAllElementColors();
				ThemeStudio::setCustomColorsEnabled(false);
			});
		}));
}

} // namespace Ui
#endif // SPARK_DESKTOP_BUILD
} // namespace Spark
