// Spark Desktop - Per-Element UI Palette Overrides & Whole-App Image/GIF/Video Wallpaper Studio 2.0.
#include "spark/ui/spark_theme_studio.h"

#include "spark/spark_i18n.h"
#include "spark/spark_settings.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QDir>
#include <QtCore/QEvent>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QMutex>
#include <QtCore/QMutexLocker>
#include <QtCore/QObject>
#include <QtCore/QPointer>
#include <QtCore/QSaveFile>
#include <QtCore/QSettings>
#include <QtCore/QThread>
#include <QtCore/QTimer>
#include <QtGui/QImage>
#include <QtGui/QImageReader>
#include <QtGui/QMovie>
#include <QtGui/QPainter>
#include <QtGui/QPainterPath>
#include <QtGui/QPixmap>
#include <QtGui/QTransform>
#include <QtWidgets/QWidget>

#include <rpl/rpl.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#if defined(SPARK_DESKTOP_BUILD)
#include "boxes/abstract_box.h"
#include "core/application.h"
#include "core/file_utilities.h"
#include "ffmpeg/ffmpeg_bytes_io_wrap.h"
#include "ffmpeg/ffmpeg_utility.h"
#include "lang/lang_keys.h"
#include "mainwindow.h"
#include "settings/settings_common.h"
#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "styles/style_settings.h"
#include "styles/style_widgets.h"
#include "ui/abstract_button.h"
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
#include "window/themes/window_theme.h"
#include "window/window_controller.h"
#include "window/window_session_controller.h"

#include <QtGui/QGuiApplication>
#include <QtWidgets/QApplication>

#include <crl/crl_on_main.h>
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
constexpr auto kKeySidebarGlassOpacity = "Theme.SidebarGlassOpacity";
constexpr auto kKeyHeaderGlassOpacity = "Theme.HeaderGlassOpacity";
constexpr auto kKeyChatGlassOpacity = "Theme.ChatGlassOpacity";

constexpr int kDefaultDimPercent = 35;
constexpr int kDefaultBlurRadius = 0;
constexpr int kDefaultGlassOpacityPercent = 78;
constexpr int kDefaultSidebarGlassOpacityPercent = 82;
constexpr int kDefaultHeaderGlassOpacityPercent = 86;
constexpr int kDefaultChatGlassOpacityPercent = 45;

constexpr int kMinDimPercent = 0;
constexpr int kMaxDimPercent = 90;
constexpr int kMinBlurRadius = 0;
constexpr int kMaxBlurRadius = 30;
constexpr int kMinGlassOpacityPercent = 10;
constexpr int kMaxGlassOpacityPercent = 98;

constexpr int kMaxCachedFrames = 90;
constexpr qint64 kMaxCacheBytes = qint64(192) * 1024 * 1024;
constexpr int kMaxVideoWidth = 1920;
constexpr int kMaxVideoHeight = 1080;

#if defined(SPARK_DESKTOP_BUILD)
constexpr crl::time kGifMinFrameIntervalMs = 16;
constexpr crl::time kLiveColorPreviewIntervalMs = 33;
#endif // SPARK_DESKTOP_BUILD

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

[[nodiscard]] bool IsVideoWallpaperPath(const QString &path) {
	return path.endsWith(QStringLiteral(".mp4"), Qt::CaseInsensitive)
		|| path.endsWith(QStringLiteral(".webm"), Qt::CaseInsensitive)
		|| path.endsWith(QStringLiteral(".mkv"), Qt::CaseInsensitive);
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
		int dimPercent,
		bool assumeOpaque = false,
		bool fastVideoMode = false) {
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

	const auto transformMode = (fastVideoMode && blurRadius > 0)
		? Qt::FastTransformation
		: Qt::SmoothTransformation;

	QImage working = (srcSize == QSize(scaledW, scaledH))
		? sourceFrame
		: sourceFrame.scaled(
			QSize(scaledW, scaledH),
			Qt::IgnoreAspectRatio,
			transformMode);
	if (working.size() != targetSize) {
		const auto x = std::max(0, (working.width() - targetW) / 2);
		const auto y = std::max(0, (working.height() - targetH) / 2);
		working = working.copy(QRect(QPoint(x, y), targetSize));
	}

	if (assumeOpaque
		&& working.format() == QImage::Format_ARGB32_Premultiplied) {
		if (working.isDetached()) {
			working.reinterpretAsFormat(QImage::Format_RGB32);
		} else {
			working = working.convertToFormat(QImage::Format_RGB32);
		}
	} else if (working.hasAlphaChannel()) {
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
		const auto downscale = fastVideoMode
			? ((blurRadius >= 8) ? 4 : 2)
			: ((blurRadius >= 12) ? 4 : 2);
		const auto smallW = std::max(16, targetW / downscale);
		const auto smallH = std::max(16, targetH / downscale);
		const auto smallRadius = std::max(
			1,
			int(std::lround((blurRadius * safeDpr) / downscale)));
		auto small = working.scaled(
			QSize(smallW, smallH),
			Qt::IgnoreAspectRatio,
			fastVideoMode ? Qt::FastTransformation : Qt::SmoothTransformation);
		if (small.format() != QImage::Format_ARGB32_Premultiplied) {
			small = std::move(small).convertToFormat(
				QImage::Format_ARGB32_Premultiplied);
		}
		auto blurred = Images::BlurLargeImage(std::move(small), smallRadius);
		working = std::move(blurred).scaled(
			targetSize,
			Qt::IgnoreAspectRatio,
			Qt::SmoothTransformation);
		if (working.format() == QImage::Format_ARGB32_Premultiplied
			&& working.isDetached()) {
			working.reinterpretAsFormat(QImage::Format_RGB32);
		}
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

void OnVideoFrameReadyMain(uint64_t generation);

class VideoWallpaperPlayer final {
public:
	struct FrameSnapshot final {
		QImage image;
		uint64_t seq = 0;
		bool hasAlpha = false;
	};

	VideoWallpaperPlayer(
		QString path,
		uint64_t generation,
		bool startPaused)
	: _path(std::move(path))
	, _generation(generation)
	, _paused(startPaused) {
	}

	~VideoWallpaperPlayer() {
		stop();
	}

	void start() {
		if (_worker.joinable()) {
			return;
		}
		_worker = std::thread([this] {
			run();
		});
	}

	void stop() {
		{
			std::lock_guard lk(_wakeMutex);
			_stopRequested.store(true, std::memory_order_release);
		}
		_wakeCv.notify_all();
		if (_worker.joinable()) {
			_worker.join();
		}
	}

	void setPaused(bool paused) {
		{
			std::lock_guard lk(_wakeMutex);
			if (_paused.load(std::memory_order_acquire) == paused) {
				return;
			}
			_paused.store(paused, std::memory_order_release);
		}
		_wakeCv.notify_all();
	}

	[[nodiscard]] bool isValid() const noexcept {
		return _valid.load(std::memory_order_acquire);
	}

	void clearUiNotifyQueued() noexcept {
		_uiNotifyQueued.store(false, std::memory_order_release);
	}

	[[nodiscard]] FrameSnapshot snapshotFrame() {
		std::lock_guard lk(_frameMutex);
		return { _latestFrame, _frameSeq, _latestHasAlpha };
	}

private:
	void notifyUiFrameReady() {
		if (_stopRequested.load(std::memory_order_acquire)) {
			return;
		}
		if (!_uiNotifyQueued.exchange(true, std::memory_order_acq_rel)) {
			const auto gen = _generation;
			crl::on_main([gen] {
				OnVideoFrameReadyMain(gen);
			});
		}
	}

	void run() {
		FFmpeg::ReadFileWrap wrap;
		wrap.file.setFileName(_path);
		if (!wrap.file.open(QIODevice::ReadOnly)) {
			return;
		}

		auto fmt = FFmpeg::MakeFormatPointer(
			&wrap,
			&FFmpeg::ReadFileWrap::Read,
			nullptr,
			&FFmpeg::ReadFileWrap::Seek);
		if (!fmt || avformat_find_stream_info(fmt.get(), nullptr) < 0) {
			return;
		}

		const int vIdx = av_find_best_stream(
			fmt.get(),
			AVMEDIA_TYPE_VIDEO,
			-1,
			-1,
			nullptr,
			0);
		if (vIdx < 0) {
			return;
		}

		AVStream *vStream = fmt->streams[vIdx];
		auto dec = FFmpeg::MakeCodecPointer({ .stream = vStream });
		if (!dec) {
			return;
		}

		const int rotation = FFmpeg::ReadRotationFromMetadata(vStream);
		const double tbSec = (vStream->time_base.num > 0 && vStream->time_base.den > 0)
			? av_q2d(vStream->time_base)
			: 0.0;

		double nativeFps = 24.0;
		if (vStream->avg_frame_rate.num > 0 && vStream->avg_frame_rate.den > 0) {
			nativeFps = av_q2d(vStream->avg_frame_rate);
		} else if (vStream->r_frame_rate.num > 0 && vStream->r_frame_rate.den > 0) {
			nativeFps = av_q2d(vStream->r_frame_rate);
		}
		if (!std::isfinite(nativeFps) || nativeFps < 1.0) {
			nativeFps = 24.0;
		}
		// Cap high-FPS sources (e.g. 60fps) to ~24fps to keep CPU low while
		// playing at real-time speed; native <= 30fps streams run at native cadence.
		const double capFps = (nativeFps > 30.0)
			? 24.0
			: std::clamp(nativeFps, 1.0, 30.0);
		const double minPublishDeltaSec = (1.0 / capFps) - 0.002;
		const double fallbackStepSec = 1.0 / std::clamp(nativeFps, 1.0, 60.0);

		auto frame = FFmpeg::MakeFramePointer();
		if (!frame) {
			return;
		}

		FFmpeg::Packet pkt;
		FFmpeg::SwscalePointer sws;
		std::array<QImage, 2> buffers;
		int bufIndex = 0;

		bool publishedAnyEver = false;

		while (!_stopRequested.load(std::memory_order_acquire)) {
			bool firstPtsValid = false;
			double firstPtsSec = 0.0;
			double lastRelSec = -1.0;
			double lastPublishedRelSec = -1.0;
			int framesInLoop = 0;
			auto loopWallStart = std::chrono::steady_clock::now();

			const auto waitIfPaused = [&]() -> bool {
				if (!_paused.load(std::memory_order_acquire)) {
					return !_stopRequested.load(std::memory_order_acquire);
				}
				std::unique_lock lk(_wakeMutex);
				const auto pauseStart = std::chrono::steady_clock::now();
				_wakeCv.wait(lk, [&] {
					return _stopRequested.load(std::memory_order_acquire)
						|| !_paused.load(std::memory_order_acquire);
				});
				loopWallStart += (std::chrono::steady_clock::now() - pauseStart);
				return !_stopRequested.load(std::memory_order_acquire);
			};

			const auto processDecodedFrames = [&]() -> bool {
				while (!_stopRequested.load(std::memory_order_acquire)) {
					const int ret = avcodec_receive_frame(dec.get(), frame.get());
					if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF || ret < 0) {
						break;
					}

					++framesInLoop;
					if (frame->width <= 0 || frame->height <= 0) {
						av_frame_unref(frame.get());
						continue;
					}

					// Decode frame 0 immediately so preview/Auto-Palette is ready,
					// then honor pause before advancing further frames.
					if (publishedAnyEver && !waitIfPaused()) {
						av_frame_unref(frame.get());
						return false;
					}

					const int64_t ts = (frame->best_effort_timestamp != AV_NOPTS_VALUE)
						? frame->best_effort_timestamp
						: frame->pts;
					double relSec = 0.0;
					if (ts != AV_NOPTS_VALUE && tbSec > 0.0) {
						const double ptsSec = double(ts) * tbSec;
						if (!firstPtsValid) {
							firstPtsValid = true;
							firstPtsSec = ptsSec;
							loopWallStart = std::chrono::steady_clock::now();
							relSec = 0.0;
						} else {
							relSec = ptsSec - firstPtsSec;
							if (!std::isfinite(relSec)
								|| relSec < lastRelSec
								|| (relSec - lastRelSec) > 5.0) {
								relSec = std::max(0.0, lastRelSec) + fallbackStepSec;
							}
						}
					} else {
						if (!firstPtsValid) {
							firstPtsValid = true;
							loopWallStart = std::chrono::steady_clock::now();
							relSec = 0.0;
						} else {
							relSec = std::max(0.0, lastRelSec) + fallbackStepSec;
						}
					}
					lastRelSec = relSec;

					// Drop intermediate frames when native FPS > 30 to cap around ~24fps
					// without running sws_scale on skipped frames.
					if (publishedAnyEver
						&& lastPublishedRelSec >= 0.0
						&& (relSec - lastPublishedRelSec) < minPublishDeltaSec) {
						av_frame_unref(frame.get());
						continue;
					}

					// Pace frame presentation in real time using steady_clock.
					if (publishedAnyEver) {
						const auto relDur = std::chrono::duration_cast<std::chrono::microseconds>(
							std::chrono::duration<double>(relSec));
						auto targetWall = loopWallStart + relDur;
						const auto now = std::chrono::steady_clock::now();
						if (now - targetWall > std::chrono::milliseconds(250)) {
							loopWallStart = now - relDur;
							targetWall = now;
						} else if (targetWall > now) {
							std::unique_lock lk(_wakeMutex);
							_wakeCv.wait_until(lk, targetWall, [&] {
								return _stopRequested.load(std::memory_order_acquire)
									|| _paused.load(std::memory_order_acquire);
							});
							if (_stopRequested.load(std::memory_order_acquire)) {
								av_frame_unref(frame.get());
								return false;
							}
							if (_paused.load(std::memory_order_acquire)) {
								lk.unlock();
								if (!waitIfPaused()) {
									av_frame_unref(frame.get());
									return false;
								}
							}
						}
					}

					const QSize rawSize(frame->width, frame->height);
					const auto aspect = FFmpeg::ValidateAspectRatio(
						(frame->sample_aspect_ratio.num > 0
							&& frame->sample_aspect_ratio.den > 0)
							? frame->sample_aspect_ratio
							: vStream->sample_aspect_ratio);
					QSize dstSize = FFmpeg::CorrectByAspect(rawSize, aspect);
					const QSize fitBounds = (rotation == 90 || rotation == 270)
						? QSize(kMaxVideoHeight, kMaxVideoWidth)
						: QSize(kMaxVideoWidth, kMaxVideoHeight);
					if (dstSize.width() > fitBounds.width()
						|| dstSize.height() > fitBounds.height()) {
						dstSize.scale(fitBounds, Qt::KeepAspectRatio);
					}
					dstSize.setWidth(std::max(2, dstSize.width() & ~1));
					dstSize.setHeight(std::max(2, dstSize.height() & ~1));

					sws = FFmpeg::MakeSwscalePointer(frame.get(), dstSize, &sws);
					if (!sws) {
						av_frame_unref(frame.get());
						continue;
					}

					QImage &slot = buffers[bufIndex];
					bufIndex = 1 - bufIndex;
					if (!FFmpeg::GoodStorageForFrame(slot, dstSize)) {
						slot = FFmpeg::CreateFrameStorage(dstSize);
					}
					if (slot.isNull()) {
						av_frame_unref(frame.get());
						continue;
					}

					uint8_t *dstSlice[1] = { slot.bits() };
					int dstStride[1] = { int(slot.bytesPerLine()) };
					sws_scale(
						sws.get(),
						frame->data,
						frame->linesize,
						0,
						frame->height,
						dstSlice,
						dstStride);

					const bool srcHasAlpha = (frame->format == AV_PIX_FMT_YUVA420P)
						|| (frame->format == AV_PIX_FMT_YUVA422P)
						|| (frame->format == AV_PIX_FMT_YUVA444P)
						|| (frame->format == AV_PIX_FMT_RGBA)
						|| (frame->format == AV_PIX_FMT_BGRA)
						|| (frame->format == AV_PIX_FMT_ARGB)
						|| (frame->format == AV_PIX_FMT_ABGR);
					if (srcHasAlpha) {
						FFmpeg::PremultiplyInplace(slot);
					}

					av_frame_unref(frame.get());

					QImage publishImg = slot;
					if (rotation == 90 || rotation == 180 || rotation == 270) {
						QTransform xform;
						xform.rotate(rotation);
						publishImg = slot.transformed(xform);
					}

					{
						std::lock_guard flk(_frameMutex);
						_latestFrame = std::move(publishImg);
						_latestHasAlpha = srcHasAlpha;
						++_frameSeq;
					}
					_valid.store(true, std::memory_order_release);
					publishedAnyEver = true;
					lastPublishedRelSec = relSec;
					notifyUiFrameReady();

					// If started paused, pause immediately after frame 0 is published.
					if (_paused.load(std::memory_order_acquire) && !waitIfPaused()) {
						return false;
					}
				}
				return true;
			};

			while (!_stopRequested.load(std::memory_order_acquire)) {
				if (publishedAnyEver && !waitIfPaused()) {
					break;
				}
				const int readRes = av_read_frame(fmt.get(), &pkt.fields());
				if (readRes < 0) {
					break;
				}
				if (pkt.fields().stream_index == vIdx) {
					int sendRes = avcodec_send_packet(dec.get(), &pkt.fields());
					if (sendRes == AVERROR(EAGAIN)) {
						if (!processDecodedFrames()) {
							av_packet_unref(&pkt.fields());
							break;
						}
						sendRes = avcodec_send_packet(dec.get(), &pkt.fields());
					}
					if (sendRes >= 0 && !processDecodedFrames()) {
						av_packet_unref(&pkt.fields());
						break;
					}
				}
				av_packet_unref(&pkt.fields());
			}

			if (_stopRequested.load(std::memory_order_acquire)) {
				break;
			}

			// Flush decoder at EOF.
			avcodec_send_packet(dec.get(), nullptr);
			processDecodedFrames();

			if (_stopRequested.load(std::memory_order_acquire)) {
				break;
			}
			if (framesInLoop <= 0) {
				break;
			}
			if (framesInLoop == 1) {
				// Single-frame video: keep frame 0 displayed without busy-looping.
				std::unique_lock lk(_wakeMutex);
				_wakeCv.wait(lk, [&] {
					return _stopRequested.load(std::memory_order_acquire);
				});
				break;
			}

			// Seamless loop back to start of video.
			const int64_t seekTarget = (vStream->start_time != AV_NOPTS_VALUE)
				? vStream->start_time
				: 0;
			if (av_seek_frame(fmt.get(), vIdx, seekTarget, AVSEEK_FLAG_BACKWARD) < 0) {
				av_seek_frame(fmt.get(), -1, 0, AVSEEK_FLAG_BACKWARD);
			}
			avcodec_flush_buffers(dec.get());
		}
	}

	QString _path;
	uint64_t _generation = 0;

	std::atomic<bool> _stopRequested{ false };
	std::atomic<bool> _paused{ false };
	std::atomic<bool> _valid{ false };
	std::atomic<bool> _uiNotifyQueued{ false };

	std::mutex _wakeMutex;
	std::condition_variable _wakeCv;

	std::mutex _frameMutex;
	QImage _latestFrame;
	uint64_t _frameSeq = 0;
	bool _latestHasAlpha = false;

	std::thread _worker;
};

#endif // SPARK_DESKTOP_BUILD

struct StudioState final {
	std::mutex mutex;
	QSettings store;
	bool initialized = false;
	bool subscribed = false;

	bool customColorsEnabled = false;
	std::array<std::optional<QColor>, kRoleCount> roleColors;

	bool wallpaperEnabled = false;
	QString wallpaperPath;
	int wallpaperDimPercent = kDefaultDimPercent;
	int wallpaperBlurRadius = kDefaultBlurRadius;
	int surfaceGlassOpacityPercent = kDefaultGlassOpacityPercent;
	int sidebarGlassOpacityPercent = kDefaultSidebarGlassOpacityPercent;
	int headerGlassOpacityPercent = kDefaultHeaderGlassOpacityPercent;
	int chatGlassOpacityPercent = kDefaultChatGlassOpacityPercent;

	std::atomic<bool> hasActiveWallpaperFlag{ false };
	std::atomic<bool> streamerModeFlag{ false };
	std::atomic<bool> anyWindowActiveAndVisibleFlag{ true };
	std::atomic<bool> shuttingDown{ false };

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

	bool isVideo = false;
	uint64_t videoGeneration = 0;
	std::unique_ptr<VideoWallpaperPlayer> videoPlayer;
	QPixmap videoProcessedPixmap;
	uint64_t videoProcessedFrameSeq = 0;
	QSize videoCacheWinSize;
	int videoCacheDprMilli = 1000;
	int videoCacheBlur = -1;
	int videoCacheDim = -1;

	std::deque<FrameCacheEntry> frameCache;
	qint64 frameCacheBytes = 0;
	QSize lastCacheWinSize;
	int lastCacheDprMilli = 1000;
	int lastCacheBlur = -1;
	int lastCacheDim = -1;

	QPointer<QObject> visibilityFilter;

	rpl::event_stream<> studioChanges;
	rpl::lifetime settingsLifetime;
#endif // SPARK_DESKTOP_BUILD

	StudioState()
	: store(SettingsFilePath(), QSettings::IniFormat) {
		store.beginGroup(QString::fromUtf8(kSettingsGroup));
	}

	~StudioState() {
#if defined(SPARK_DESKTOP_BUILD)
		shuttingDown.store(true, std::memory_order_release);
		if (videoPlayer) {
			videoPlayer->stop();
			videoPlayer.reset();
		}
#endif // SPARK_DESKTOP_BUILD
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

void ClearVideoProcessedCacheLocked(StudioState &s) {
	s.videoProcessedPixmap = QPixmap();
	s.videoProcessedFrameSeq = 0;
	s.videoCacheWinSize = QSize();
	s.videoCacheBlur = -1;
	s.videoCacheDim = -1;
}

void UpdateActiveFlagLocked(StudioState &s) {
	const auto mediaReady = s.isVideo
		? (s.videoPlayer && s.videoPlayer->isValid())
		: s.isAnimated
		? (s.movie && s.movie->isValid())
		: !s.staticImage.isNull();
	s.hasActiveWallpaperFlag.store(
		s.wallpaperEnabled && mediaReady,
		std::memory_order_release);
}

void SyncMoviePlaybackLocked(StudioState &s) {
	const auto canAnimate = s.wallpaperEnabled
		&& !s.shuttingDown.load(std::memory_order_acquire)
		&& !s.streamerModeFlag.load(std::memory_order_acquire)
		&& s.anyWindowActiveAndVisibleFlag.load(std::memory_order_acquire);

	if (s.movie) {
		const auto shouldPlay = canAnimate && (s.movie->frameCount() != 1);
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
			if (s.gifThrottleTimer) {
				s.gifThrottleTimer->stop();
			}
			s.gifRepaintPending = false;
		}
	}

	if (s.videoPlayer) {
		s.videoPlayer->setPaused(!canAnimate);
	}
}

void NotifyStudioChanged() {
	if (State().shuttingDown.load(std::memory_order_acquire)) {
		return;
	}
	if (!IsMainGuiThread()) {
		crl::on_main([] {
			NotifyStudioChanged();
		});
		return;
	}
	State().studioChanges.fire({});
	UpdateAllWindows();
}

void OnVideoFrameReadyMain(uint64_t generation) {
	auto &s = State();
	if (s.shuttingDown.load(std::memory_order_acquire)) {
		return;
	}
	bool shouldRepaint = false;
	{
		std::lock_guard lock(s.mutex);
		if (!s.isVideo
			|| !s.videoPlayer
			|| s.videoGeneration != generation) {
			return;
		}
		s.videoPlayer->clearUiNotifyQueued();
		UpdateActiveFlagLocked(s);
		shouldRepaint = s.wallpaperEnabled
			&& !s.streamerModeFlag.load(std::memory_order_acquire)
			&& s.anyWindowActiveAndVisibleFlag.load(std::memory_order_acquire);
	}
	if (shouldRepaint) {
		State().studioChanges.fire({});
		UpdateAllWindows();
	}
}

[[nodiscard]] bool ComputeAnyWindowActiveAndVisible(
		const QWidget *hidingWindow = nullptr) {
	if (!IsMainGuiThread()) {
		return true;
	}
	const auto appState = QGuiApplication::applicationState();
	if (appState == Qt::ApplicationSuspended
		|| appState == Qt::ApplicationHidden) {
		return false;
	}

	const auto isWindowVisibleNow = [hidingWindow](const QWidget *w) {
		if (!w || w == hidingWindow) {
			return false;
		}
		return w->isVisible()
			&& !w->isMinimized()
			&& !(w->windowState() & Qt::WindowMinimized);
	};

	bool foundAppWindow = false;
	bool anyVisible = false;
	if (Core::IsAppLaunched()) {
		Core::App().enumerateWindows([&](not_null<Window::Controller*> window) {
			foundAppWindow = true;
			if (isWindowVisibleNow(window->widget())) {
				anyVisible = true;
			}
		});
	}
	if (foundAppWindow) {
		return anyVisible;
	}

	for (const auto *w : QApplication::topLevelWidgets()) {
		if (!w || !w->isWindow()) {
			continue;
		}
		const auto type = w->windowType();
		if (type == Qt::ToolTip || type == Qt::Popup) {
			continue;
		}
		if (isWindowVisibleNow(w)) {
			return true;
		}
	}
	return false;
}

void RefreshWindowVisibilityState(const QWidget *hidingWindow = nullptr) {
	auto &s = State();
	if (s.shuttingDown.load(std::memory_order_acquire) || !IsMainGuiThread()) {
		return;
	}
	const bool visible = ComputeAnyWindowActiveAndVisible(hidingWindow);
	const bool previous = s.anyWindowActiveAndVisibleFlag.exchange(
		visible,
		std::memory_order_acq_rel);
	if (visible == previous) {
		return;
	}
	bool hadAnimatedOrVideo = false;
	{
		std::lock_guard lock(s.mutex);
		hadAnimatedOrVideo = s.isAnimated || s.isVideo;
		SyncMoviePlaybackLocked(s);
	}
	if (visible && hadAnimatedOrVideo) {
		NotifyStudioChanged();
	}
}

class AppVisibilityEventFilter final : public QObject {
public:
	explicit AppVisibilityEventFilter(QObject *parent = nullptr)
	: QObject(parent) {
	}

protected:
	bool eventFilter(QObject *watched, QEvent *event) override {
		if (!event) {
			return false;
		}
		switch (event->type()) {
		case QEvent::ApplicationStateChange:
			RefreshWindowVisibilityState();
			break;
		case QEvent::WindowStateChange:
		case QEvent::Show:
			if (const auto *w = qobject_cast<const QWidget*>(watched)) {
				if (w->isWindow()) {
					RefreshWindowVisibilityState();
				}
			}
			break;
		case QEvent::Hide:
			if (const auto *w = qobject_cast<const QWidget*>(watched)) {
				if (w->isWindow()) {
					RefreshWindowVisibilityState(w);
				}
			}
			break;
		default:
			break;
		}
		return false;
	}
};

void ShutdownStudioMediaMain() {
	auto &s = State();
	s.shuttingDown.store(true, std::memory_order_release);
	std::unique_ptr<VideoWallpaperPlayer> oldVideo;
	{
		std::lock_guard lock(s.mutex);
		oldVideo = std::move(s.videoPlayer);
		++s.videoGeneration;
		s.isVideo = false;
		s.isAnimated = false;
		if (s.movie) {
			s.movie->stop();
			s.movie.reset();
		}
		if (s.gifThrottleTimer) {
			s.gifThrottleTimer->stop();
			s.gifThrottleTimer.reset();
		}
		s.gifRepaintPending = false;
		ClearFrameCacheLocked(s);
		ClearVideoProcessedCacheLocked(s);
		s.hasActiveWallpaperFlag.store(false, std::memory_order_release);
	}
	if (oldVideo) {
		oldVideo->stop();
		oldVideo.reset();
	}
}

void InstallVisibilityFilterOnceMain() {
	if (!IsMainGuiThread()) {
		return;
	}
	auto *app = QCoreApplication::instance();
	if (!app) {
		return;
	}
	auto &s = State();
	if (!s.visibilityFilter) {
		auto *filter = new AppVisibilityEventFilter(app);
		app->installEventFilter(filter);
		s.visibilityFilter = filter;
		QObject::connect(
			app,
			&QCoreApplication::aboutToQuit,
			[] {
				ShutdownStudioMediaMain();
			});
	}
	const bool visible = ComputeAnyWindowActiveAndVisible();
	s.anyWindowActiveAndVisibleFlag.store(visible, std::memory_order_release);
	std::lock_guard lock(s.mutex);
	SyncMoviePlaybackLocked(s);
}

void ReloadWallpaperMediaMain() {
	if (State().shuttingDown.load(std::memory_order_acquire)) {
		return;
	}
	if (!IsMainGuiThread()) {
		crl::on_main([] {
			ReloadWallpaperMediaMain();
		});
		return;
	}

	auto &s = State();
	QString targetPath;
	bool enabled = false;
	std::unique_ptr<VideoWallpaperPlayer> oldVideoToStop;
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
			s.isVideo = false;
			++s.videoGeneration;
			oldVideoToStop = std::move(s.videoPlayer);
			ClearFrameCacheLocked(s);
			ClearVideoProcessedCacheLocked(s);
			UpdateActiveFlagLocked(s);
		} else if (s.loadedMediaPath == targetPath
			&& ((s.isVideo && s.videoPlayer)
				|| (s.isAnimated && s.movie && s.movie->isValid())
				|| (!s.isVideo && !s.isAnimated && !s.staticImage.isNull()))) {
			SyncMoviePlaybackLocked(s);
			UpdateActiveFlagLocked(s);
			return;
		}
	}

	if (oldVideoToStop) {
		oldVideoToStop->stop();
		oldVideoToStop.reset();
	}
	if (!enabled || targetPath.isEmpty()) {
		return;
	}

	const bool isVideoFile = IsVideoWallpaperPath(targetPath)
		&& QFileInfo::exists(targetPath);

	if (isVideoFile) {
		std::unique_ptr<VideoWallpaperPlayer> prevVideo;
		{
			std::lock_guard lock(s.mutex);
			if (s.wallpaperPath != targetPath || !s.wallpaperEnabled) {
				return;
			}
			ClearFrameCacheLocked(s);
			ClearVideoProcessedCacheLocked(s);
			if (s.movie) {
				s.movie->stop();
				s.movie.reset();
			}
			if (s.gifThrottleTimer) {
				s.gifThrottleTimer->stop();
			}
			s.gifRepaintPending = false;
			s.staticImage = QImage();
			s.isAnimated = false;
			s.isVideo = true;
			s.loadedMediaPath = targetPath;
			prevVideo = std::move(s.videoPlayer);
			const auto gen = ++s.videoGeneration;
			const bool startPaused = !s.wallpaperEnabled
				|| s.streamerModeFlag.load(std::memory_order_acquire)
				|| !s.anyWindowActiveAndVisibleFlag.load(std::memory_order_acquire);
			s.videoPlayer = std::make_unique<VideoWallpaperPlayer>(
				targetPath,
				gen,
				startPaused);
			s.videoPlayer->start();
			UpdateActiveFlagLocked(s);
		}
		if (prevVideo) {
			prevVideo->stop();
			prevVideo.reset();
		}
		return;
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

	std::unique_ptr<VideoWallpaperPlayer> prevVideo;
	{
		std::lock_guard lock(s.mutex);
		if (s.wallpaperPath != targetPath || !s.wallpaperEnabled) {
			return;
		}
		ClearFrameCacheLocked(s);
		ClearVideoProcessedCacheLocked(s);
		prevVideo = std::move(s.videoPlayer);
		++s.videoGeneration;
		s.isVideo = false;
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
						bool allow = false;
						{
							std::lock_guard lk(st.mutex);
							st.gifRepaintPending = false;
							st.lastGifRepaintMs = crl::now();
							allow = st.wallpaperEnabled
								&& !st.shuttingDown.load(std::memory_order_acquire)
								&& !st.streamerModeFlag.load(std::memory_order_acquire)
								&& st.anyWindowActiveAndVisibleFlag.load(std::memory_order_acquire);
						}
						if (allow) {
							State().studioChanges.fire({});
							UpdateAllWindows();
						}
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
							|| st.shuttingDown.load(std::memory_order_acquire)
							|| st.streamerModeFlag.load(std::memory_order_acquire)
							|| !st.anyWindowActiveAndVisibleFlag.load(std::memory_order_acquire)) {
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

	if (prevVideo) {
		prevVideo->stop();
		prevVideo.reset();
	}
}

[[nodiscard]] QImage AcquireCurrentWallpaperSourceImage() {
	auto &s = State();
	std::lock_guard lock(s.mutex);
	if (s.isVideo && s.videoPlayer && s.videoPlayer->isValid()) {
		return s.videoPlayer->snapshotFrame().image;
	}
	if (s.isAnimated && s.movie && s.movie->isValid()) {
		return s.movie->currentImage();
	}
	if (!s.staticImage.isNull()) {
		return s.staticImage;
	}
	return QImage();
}

[[nodiscard]] bool HasLoadedWallpaperFrame() {
	auto &s = State();
	std::lock_guard lock(s.mutex);
	if (!s.wallpaperEnabled) {
		return false;
	}
	if (s.isVideo) {
		return s.videoPlayer && s.videoPlayer->isValid();
	}
	if (s.isAnimated) {
		return s.movie && s.movie->isValid();
	}
	return !s.staticImage.isNull();
}

[[nodiscard]] QPixmap AcquireWindowWallpaperPixmap(
		const QSize &logicalWinSize,
		qreal dpr) {
	auto &s = State();
	const auto dprMilli = std::max(1000, int(std::lround(dpr * 1000.0)));

	bool isVideo = false;
	int blur = 0;
	int dim = 0;
	uint64_t videoGen = 0;
	VideoWallpaperPlayer::FrameSnapshot videoSnap;

	{
		std::lock_guard lock(s.mutex);
		if (!s.wallpaperEnabled || logicalWinSize.isEmpty()) {
			return QPixmap();
		}
		blur = s.wallpaperBlurRadius;
		dim = s.wallpaperDimPercent;
		isVideo = s.isVideo;

		if (isVideo) {
			if (!s.videoPlayer || !s.videoPlayer->isValid()) {
				return QPixmap();
			}
			videoGen = s.videoGeneration;
			videoSnap = s.videoPlayer->snapshotFrame();
			if (videoSnap.image.isNull()) {
				return QPixmap();
			}
			if (!s.videoProcessedPixmap.isNull()
				&& s.videoProcessedFrameSeq == videoSnap.seq
				&& s.videoCacheWinSize == logicalWinSize
				&& s.videoCacheDprMilli == dprMilli
				&& s.videoCacheBlur == blur
				&& s.videoCacheDim == dim) {
				return s.videoProcessedPixmap;
			}
		} else {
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
	}

	// Video wallpaper path: process outside StudioState::mutex and keep only
	// 1 current processed QPixmap in RAM for all widgets in this paint pass.
	QPixmap processed = BuildProcessedPixmap(
		videoSnap.image,
		logicalWinSize,
		dpr,
		blur,
		dim,
		!videoSnap.hasAlpha,
		true);
	if (processed.isNull()) {
		return QPixmap();
	}
	{
		std::lock_guard lock(s.mutex);
		if (s.isVideo
			&& s.videoGeneration == videoGen
			&& s.wallpaperEnabled) {
			s.videoProcessedPixmap = processed;
			s.videoProcessedFrameSeq = videoSnap.seq;
			s.videoCacheWinSize = logicalWinSize;
			s.videoCacheDprMilli = dprMilli;
			s.videoCacheBlur = blur;
			s.videoCacheDim = dim;
		}
	}
	return processed;
}

[[nodiscard]] int ResolveGlassOpacityForWidget(
		const QWidget *widget,
		const QWidget *topWin,
		const QPoint &offset,
		const QColor &baseTintColor,
		ThemeSurfaceKind surface) {
	switch (surface) {
	case ThemeSurfaceKind::Sidebar:
		return ThemeStudio::sidebarGlassOpacityPercent();
	case ThemeSurfaceKind::Header:
		return ThemeStudio::headerGlassOpacityPercent();
	case ThemeSurfaceKind::Chat:
		return ThemeStudio::chatGlassOpacityPercent();
	case ThemeSurfaceKind::Generic:
		break;
	}
	// Smart fallback for legacy 4/5-arg upstream call sites passing Generic:
	// Header bars sit at the top edge and have compact height (<= 96px).
	if (widget && topWin) {
		if ((widget->height() > 0 && widget->height() <= 96 && offset.y() <= 64)
			|| baseTintColor == st::topBarBg->c
			|| baseTintColor == st::titleBg->c
			|| baseTintColor == st::titleBgActive->c) {
			return ThemeStudio::headerGlassOpacityPercent();
		}
		// Left sidebar / folder rail widgets sit near x == 0 and are narrower than the window.
		if ((offset.x() <= 120 && widget->width() < (topWin->width() * 2) / 3)
			|| baseTintColor == st::dialogsBg->c
			|| baseTintColor == st::dialogsBgOver->c
			|| baseTintColor == st::sideBarBg->c) {
			return ThemeStudio::sidebarGlassOpacityPercent();
		}
	}
	return ThemeStudio::surfaceGlassOpacityPercent();
}

// In-memory live preview helper (does not touch QSettings disk store).
void PreviewElementColorLive(
		UiElementColorRole role,
		std::optional<QColor> color,
		bool customEnabled) {
	ThemeStudio::ensureInitialized();
	{
		auto &s = State();
		std::lock_guard lock(s.mutex);
		s.roleColors[RoleIndex(role)] = color;
		s.customColorsEnabled = customEnabled;
	}
	ThemeStudio::applyPaletteOverrides(true);
	NotifyStudioChanged();
}

// Force-persists element color + customColorsEnabled even if already previewed in memory.
void CommitElementColorState(
		UiElementColorRole role,
		std::optional<QColor> color,
		bool customEnabled) {
	ThemeStudio::ensureInitialized();
	{
		auto &s = State();
		std::lock_guard lock(s.mutex);
		s.roleColors[RoleIndex(role)] = color;
		s.customColorsEnabled = customEnabled;
		const auto key = QString::fromUtf8(kKeyColorPrefix)
			+ QString::fromUtf8(RoleKeySuffix(role));
		if (color && color->isValid()) {
			s.store.setValue(key, EncodeColor(*color));
		} else {
			s.store.remove(key);
		}
		s.store.setValue(
			QString::fromUtf8(kKeyCustomColorsEnabled),
			customEnabled);
		s.store.sync();
	}
	ThemeStudio::applyPaletteOverrides(true);
	NotifyStudioChanged();
}

// Applies all 8 role colors + customColorsEnabled in a single atomic sync + single repaint.
void ApplyPaletteBatch(
		const std::array<std::optional<QColor>, kRoleCount> &colors,
		bool enableCustomColors) {
	ThemeStudio::ensureInitialized();
	{
		auto &s = State();
		std::lock_guard lock(s.mutex);
		s.customColorsEnabled = enableCustomColors;
		s.store.setValue(
			QString::fromUtf8(kKeyCustomColorsEnabled),
			enableCustomColors);
		for (auto i = 0; i < kRoleCount; ++i) {
			s.roleColors[i] = colors[i];
			const auto key = QString::fromUtf8(kKeyColorPrefix)
				+ QString::fromUtf8(RoleKeySuffix(RoleFromIndex(i)));
			if (colors[i] && colors[i]->isValid()) {
				s.store.setValue(key, EncodeColor(*colors[i]));
			} else {
				s.store.remove(key);
			}
		}
		s.store.sync();
	}
	ThemeStudio::applyPaletteOverrides(true);
	NotifyStudioChanged();
}

// ---- Magic Palette: fast 64x64 quantized HSL bucket dominant-color extractor ----
struct ColorBucket final {
	double weight = 0.0;
	double vibrantWeight = 0.0;
	double sumR = 0.0;
	double sumG = 0.0;
	double sumB = 0.0;
	int count = 0;
};

[[nodiscard]] std::optional<std::array<std::optional<QColor>, kRoleCount>> ExtractMagicPalette(
		const QImage &src) {
	if (src.isNull() || src.width() <= 0 || src.height() <= 0) {
		return std::nullopt;
	}

	constexpr int kSampleSize = 64;
	constexpr int kHueBins = 24;
	constexpr int kSatBins = 4;
	constexpr int kLightBins = 4;
	constexpr int kTotalBins = kHueBins * kSatBins * kLightBins;

	const QImage small = src.scaled(
		kSampleSize,
		kSampleSize,
		Qt::IgnoreAspectRatio,
		Qt::SmoothTransformation
	).convertToFormat(QImage::Format_RGB32);
	if (small.isNull()) {
		return std::nullopt;
	}

	std::array<ColorBucket, kTotalBins> buckets{};

	for (int y = 0; y < small.height(); ++y) {
		const auto *row = reinterpret_cast<const QRgb*>(small.constScanLine(y));
		for (int x = 0; x < small.width(); ++x) {
			const QRgb px = row[x];
			const int r = qRed(px);
			const int g = qGreen(px);
			const int b = qBlue(px);
			const QColor c(r, g, b);

			int hue = c.hslHue();
			int sat = c.hslSaturation();
			const int light = c.lightness();
			if (hue < 0) {
				hue = 0;
				sat = 0;
			}

			const int hBin = std::clamp(hue / 15, 0, kHueBins - 1);
			const int sBin = std::clamp((sat * kSatBins) / 256, 0, kSatBins - 1);
			const int lBin = std::clamp((light * kLightBins) / 256, 0, kLightBins - 1);
			const int idx = (hBin * kSatBins + sBin) * kLightBins + lBin;

			const double sNorm = sat / 255.0;
			const double lNorm = light / 255.0;
			const double lScore = std::max(0.0, 1.0 - std::abs(lNorm - 0.52) * 2.1);
			const double vib = (sNorm * sNorm) * (0.25 + 0.75 * lScore);

			auto &bucket = buckets[idx];
			bucket.count += 1;
			bucket.weight += 1.0;
			bucket.vibrantWeight += vib;
			bucket.sumR += r;
			bucket.sumG += g;
			bucket.sumB += b;
		}
	}

	auto bucketColor = [](const ColorBucket &b) -> QColor {
		if (b.count <= 0) {
			return QColor(56, 189, 248);
		}
		return QColor(
			std::clamp(int(std::lround(b.sumR / b.count)), 0, 255),
			std::clamp(int(std::lround(b.sumG / b.count)), 0, 255),
			std::clamp(int(std::lround(b.sumB / b.count)), 0, 255));
	};

	int bestAccentIdx = -1;
	double bestAccentScore = -1.0;
	int bestDominantIdx = -1;
	double bestDominantWeight = -1.0;

	for (int i = 0; i < kTotalBins; ++i) {
		const auto &b = buckets[i];
		if (b.count <= 0) {
			continue;
		}
		if (b.count >= 4 && b.vibrantWeight > bestAccentScore) {
			bestAccentScore = b.vibrantWeight;
			bestAccentIdx = i;
		}
		const int sBin = (i / kLightBins) % kSatBins;
		if (sBin >= 1 && b.count >= 12 && b.weight > bestDominantWeight) {
			bestDominantWeight = b.weight;
			bestDominantIdx = i;
		}
	}

	if (bestAccentIdx < 0) {
		for (int i = 0; i < kTotalBins; ++i) {
			if (buckets[i].count > 0 && buckets[i].weight > bestAccentScore) {
				bestAccentScore = buckets[i].weight;
				bestAccentIdx = i;
			}
		}
	}

	QColor accentSample = (bestAccentIdx >= 0)
		? bucketColor(buckets[bestAccentIdx])
		: QColor(56, 189, 248);
	int accentH = accentSample.hslHue();
	int accentS = accentSample.hslSaturation();
	if (accentH < 0 || accentS < 36 || bestAccentScore < 1.5) {
		// Monochrome or very muted image fallback: crisp cool slate-blue accent.
		accentH = 212;
		accentS = 165;
	} else {
		accentH = ((accentH % 360) + 360) % 360;
	}

	int bgH = accentH;
	int domSat = accentS;
	if (bestDominantIdx >= 0) {
		const QColor domSample = bucketColor(buckets[bestDominantIdx]);
		if (domSample.hslHue() >= 0) {
			bgH = ((domSample.hslHue() % 360) + 360) % 360;
			domSat = domSample.hslSaturation();
		}
	}

	const bool nightMode = Window::Theme::IsNightMode();
	std::array<std::optional<QColor>, kRoleCount> out;

	const auto makeHsl = [](int h, int s, int l) -> QColor {
		const int normH = ((h % 360) + 360) % 360;
		return QColor::fromHsl(
			normH,
			std::clamp(s, 0, 255),
			std::clamp(l, 0, 255)).toRgb();
	};

	if (nightMode) {
		const int bgSat = std::clamp(domSat / 4, 18, 54);
		const int resolvedAccentS = std::clamp(accentS, 140, 245);
		out[RoleIndex(UiElementColorRole::HeaderBg)] = makeHsl(bgH, bgSat, 22);
		out[RoleIndex(UiElementColorRole::SidebarBg)] = makeHsl(bgH, bgSat, 30);
		out[RoleIndex(UiElementColorRole::ComposerBg)] = makeHsl(bgH, bgSat, 28);
		out[RoleIndex(UiElementColorRole::IncomingBubbleBg)] = makeHsl(bgH, std::clamp(bgSat + 8, 22, 66), 42);
		out[RoleIndex(UiElementColorRole::SidebarActiveBg)] = makeHsl(accentH, std::clamp(bgSat + 26, 40, 102), 54);
		out[RoleIndex(UiElementColorRole::OutgoingBubbleBg)] = makeHsl(accentH, std::clamp(resolvedAccentS / 2, 58, 134), 66);
		out[RoleIndex(UiElementColorRole::AccentColor)] = makeHsl(accentH, resolvedAccentS, 168);
		out[RoleIndex(UiElementColorRole::PrimaryTextFg)] = makeHsl(bgH, 24, 240);
	} else {
		const int bgSat = std::clamp(domSat / 4, 16, 48);
		const int resolvedAccentS = std::clamp(accentS, 140, 240);
		out[RoleIndex(UiElementColorRole::HeaderBg)] = makeHsl(bgH, bgSat, 238);
		out[RoleIndex(UiElementColorRole::SidebarBg)] = makeHsl(bgH, bgSat, 246);
		out[RoleIndex(UiElementColorRole::ComposerBg)] = makeHsl(bgH, bgSat, 248);
		out[RoleIndex(UiElementColorRole::IncomingBubbleBg)] = makeHsl(bgH, bgSat, 252);
		out[RoleIndex(UiElementColorRole::SidebarActiveBg)] = makeHsl(accentH, std::clamp(resolvedAccentS / 2, 56, 132), 220);
		out[RoleIndex(UiElementColorRole::OutgoingBubbleBg)] = makeHsl(accentH, std::clamp(resolvedAccentS / 2, 66, 146), 226);
		out[RoleIndex(UiElementColorRole::AccentColor)] = makeHsl(accentH, resolvedAccentS, 118);
		out[RoleIndex(UiElementColorRole::PrimaryTextFg)] = makeHsl(bgH, 28, 28);
	}

	return out;
}

[[nodiscard]] QByteArray ExportThemeToJsonBytes() {
	ThemeStudio::ensureInitialized();
	QJsonObject root;
	root.insert(QStringLiteral("format"), QStringLiteral("sparktheme"));
	root.insert(QStringLiteral("version"), 2);
	root.insert(
		QStringLiteral("customColorsEnabled"),
		ThemeStudio::customColorsEnabled());

	QJsonObject colorsObj;
	for (auto i = 0; i < kRoleCount; ++i) {
		const auto role = RoleFromIndex(i);
		if (const auto color = ThemeStudio::elementColor(role);
			color && color->isValid()) {
			colorsObj.insert(
				QString::fromUtf8(RoleKeySuffix(role)),
				EncodeColor(*color));
		}
	}
	root.insert(QStringLiteral("elementColors"), colorsObj);
	root.insert(
		QStringLiteral("wallpaperEnabled"),
		ThemeStudio::wallpaperEnabled());
	const auto wpPath = ThemeStudio::wallpaperPath();
	if (!wpPath.isEmpty()) {
		root.insert(QStringLiteral("wallpaperPath"), wpPath);
	}
	root.insert(
		QStringLiteral("wallpaperDimPercent"),
		ThemeStudio::wallpaperDimPercent());
	root.insert(
		QStringLiteral("wallpaperBlurRadius"),
		ThemeStudio::wallpaperBlurRadius());
	root.insert(
		QStringLiteral("surfaceGlassOpacityPercent"),
		ThemeStudio::surfaceGlassOpacityPercent());
	root.insert(
		QStringLiteral("sidebarGlassOpacityPercent"),
		ThemeStudio::sidebarGlassOpacityPercent());
	root.insert(
		QStringLiteral("headerGlassOpacityPercent"),
		ThemeStudio::headerGlassOpacityPercent());
	root.insert(
		QStringLiteral("chatGlassOpacityPercent"),
		ThemeStudio::chatGlassOpacityPercent());

	return QJsonDocument(root).toJson(QJsonDocument::Indented);
}

[[nodiscard]] bool ImportThemeFromJsonBytes(
		const QByteArray &bytes,
		QString *outMessage) {
	ThemeStudio::ensureInitialized();
	QJsonParseError parseError{};
	const auto doc = QJsonDocument::fromJson(bytes, &parseError);
	if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
		if (outMessage) {
			*outMessage = Spark::Tr(
				"Invalid JSON theme file.",
				"Некорректный JSON-файл темы.",
				"Ungültige JSON-Designdatei.");
		}
		return false;
	}

	QJsonObject obj = doc.object();
	if (obj.contains(QStringLiteral("themeStudio"))
		&& obj.value(QStringLiteral("themeStudio")).isObject()) {
		obj = obj.value(QStringLiteral("themeStudio")).toObject();
	}

	const bool looksLikeTheme =
		(obj.value(QStringLiteral("format")).toString() == QStringLiteral("sparktheme"))
		|| obj.contains(QStringLiteral("elementColors"))
		|| obj.contains(QStringLiteral("customColorsEnabled"))
		|| obj.contains(QStringLiteral("wallpaperDimPercent"))
		|| obj.contains(QStringLiteral("wallpaperBlurRadius"))
		|| obj.contains(QStringLiteral("surfaceGlassOpacityPercent"))
		|| obj.contains(QStringLiteral("sidebarGlassOpacityPercent"))
		|| obj.contains(QStringLiteral("headerGlassOpacityPercent"))
		|| obj.contains(QStringLiteral("chatGlassOpacityPercent"))
		|| obj.contains(QStringLiteral("wallpaperPath"));
	if (!looksLikeTheme) {
		if (outMessage) {
			*outMessage = Spark::Tr(
				"File does not contain Spark theme settings.",
				"Файл не содержит настроек темы Spark.",
				"Datei enthält keine Spark-Designeinstellungen.");
		}
		return false;
	}

	bool wallpaperChanged = false;
	bool missingWallpaperFile = false;
	{
		auto &s = State();
		std::lock_guard lock(s.mutex);

		if (const auto v = obj.value(QStringLiteral("customColorsEnabled")); v.isBool()) {
			s.customColorsEnabled = v.toBool();
			s.store.setValue(
				QString::fromUtf8(kKeyCustomColorsEnabled),
				s.customColorsEnabled);
		}

		if (const auto colorsVal = obj.value(QStringLiteral("elementColors")); colorsVal.isObject()) {
			const auto co = colorsVal.toObject();
			for (auto i = 0; i < kRoleCount; ++i) {
				const auto role = RoleFromIndex(i);
				const auto nameKey = QString::fromUtf8(RoleKeySuffix(role));
				const auto numKey = QString::number(i);
				std::optional<QColor> parsed;
				if (const auto cv = co.value(nameKey); cv.isString()) {
					parsed = DecodeColor(cv.toString());
				} else if (const auto nv = co.value(numKey); nv.isString()) {
					parsed = DecodeColor(nv.toString());
				}
				s.roleColors[i] = parsed;
				const auto storeKey = QString::fromUtf8(kKeyColorPrefix) + nameKey;
				if (parsed && parsed->isValid()) {
					s.store.setValue(storeKey, EncodeColor(*parsed));
				} else {
					s.store.remove(storeKey);
				}
			}
		}

		if (const auto v = obj.value(QStringLiteral("wallpaperDimPercent")); v.isDouble()) {
			s.wallpaperDimPercent = std::clamp(v.toInt(), kMinDimPercent, kMaxDimPercent);
			s.store.setValue(QString::fromUtf8(kKeyWallpaperDim), s.wallpaperDimPercent);
		}
		if (const auto v = obj.value(QStringLiteral("wallpaperBlurRadius")); v.isDouble()) {
			s.wallpaperBlurRadius = std::clamp(v.toInt(), kMinBlurRadius, kMaxBlurRadius);
			s.store.setValue(QString::fromUtf8(kKeyWallpaperBlur), s.wallpaperBlurRadius);
		}
		if (const auto v = obj.value(QStringLiteral("surfaceGlassOpacityPercent")); v.isDouble()) {
			s.surfaceGlassOpacityPercent = std::clamp(
				v.toInt(),
				kMinGlassOpacityPercent,
				kMaxGlassOpacityPercent);
			s.store.setValue(
				QString::fromUtf8(kKeySurfaceGlassOpacity),
				s.surfaceGlassOpacityPercent);
		}
		if (const auto v = obj.value(QStringLiteral("sidebarGlassOpacityPercent")); v.isDouble()) {
			s.sidebarGlassOpacityPercent = std::clamp(
				v.toInt(),
				kMinGlassOpacityPercent,
				kMaxGlassOpacityPercent);
			s.store.setValue(
				QString::fromUtf8(kKeySidebarGlassOpacity),
				s.sidebarGlassOpacityPercent);
		}
		if (const auto v = obj.value(QStringLiteral("headerGlassOpacityPercent")); v.isDouble()) {
			s.headerGlassOpacityPercent = std::clamp(
				v.toInt(),
				kMinGlassOpacityPercent,
				kMaxGlassOpacityPercent);
			s.store.setValue(
				QString::fromUtf8(kKeyHeaderGlassOpacity),
				s.headerGlassOpacityPercent);
		}
		if (const auto v = obj.value(QStringLiteral("chatGlassOpacityPercent")); v.isDouble()) {
			s.chatGlassOpacityPercent = std::clamp(
				v.toInt(),
				kMinGlassOpacityPercent,
				kMaxGlassOpacityPercent);
			s.store.setValue(
				QString::fromUtf8(kKeyChatGlassOpacity),
				s.chatGlassOpacityPercent);
		}

		const auto wpPathVal = obj.value(QStringLiteral("wallpaperPath"));
		const auto wpEnabledVal = obj.value(QStringLiteral("wallpaperEnabled"));
		if (wpPathVal.isString()) {
			const auto importedPath = wpPathVal.toString().trimmed();
			if (!importedPath.isEmpty()) {
				if (QFileInfo::exists(importedPath)) {
					s.wallpaperPath = importedPath;
					s.store.setValue(QString::fromUtf8(kKeyWallpaperPath), importedPath);
					s.wallpaperEnabled = wpEnabledVal.isBool() ? wpEnabledVal.toBool() : true;
					s.store.setValue(
						QString::fromUtf8(kKeyWallpaperEnabled),
						s.wallpaperEnabled);
					wallpaperChanged = true;
				} else {
					missingWallpaperFile = true;
				}
			} else if (wpEnabledVal.isBool() && !wpEnabledVal.toBool()) {
				s.wallpaperEnabled = false;
				s.wallpaperPath.clear();
				s.store.setValue(QString::fromUtf8(kKeyWallpaperEnabled), false);
				s.store.remove(QString::fromUtf8(kKeyWallpaperPath));
				wallpaperChanged = true;
			}
		} else if (wpEnabledVal.isBool()) {
			const bool nextEnabled = wpEnabledVal.toBool();
			if (s.wallpaperEnabled != nextEnabled) {
				s.wallpaperEnabled = nextEnabled;
				s.store.setValue(QString::fromUtf8(kKeyWallpaperEnabled), nextEnabled);
				wallpaperChanged = true;
			}
		}

		s.store.sync();
	}

	ThemeStudio::applyPaletteOverrides(true);
	if (wallpaperChanged) {
		ReloadWallpaperMediaMain();
	}
	NotifyStudioChanged();

	if (outMessage) {
		*outMessage = missingWallpaperFile
			? Spark::Tr(
				"Theme imported (wallpaper file not found on this device).",
				"Тема импортирована (файл обоев не найден на этом устройстве).",
				"Design importiert (Hintergrunddatei auf diesem Gerät nicht gefunden).")
			: Spark::Tr(
				"Theme imported successfully.",
				"Тема успешно импортирована.",
				"Design erfolgreich importiert.");
	}
	return true;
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
		s.sidebarGlassOpacityPercent = std::clamp(
			s.store.value(
				QString::fromUtf8(kKeySidebarGlassOpacity),
				kDefaultSidebarGlassOpacityPercent).toInt(),
			kMinGlassOpacityPercent,
			kMaxGlassOpacityPercent);
		s.headerGlassOpacityPercent = std::clamp(
			s.store.value(
				QString::fromUtf8(kKeyHeaderGlassOpacity),
				kDefaultHeaderGlassOpacityPercent).toInt(),
			kMinGlassOpacityPercent,
			kMaxGlassOpacityPercent);
		s.chatGlassOpacityPercent = std::clamp(
			s.store.value(
				QString::fromUtf8(kKeyChatGlassOpacity),
				kDefaultChatGlassOpacityPercent).toInt(),
			kMinGlassOpacityPercent,
			kMaxGlassOpacityPercent);

		s.streamerModeFlag.store(
			SparkSettings::streamerMode(),
			std::memory_order_release);

		if (!s.subscribed) {
			s.subscribed = true;
			shouldSubscribe = true;
		}
		shouldLoadMedia = s.wallpaperEnabled && !s.wallpaperPath.isEmpty();
	}

#if defined(SPARK_DESKTOP_BUILD)
	if (shouldSubscribe) {
		auto subscribe = [] {
			InstallVisibilityFilterOnceMain();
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
	if (State().shuttingDown.load(std::memory_order_acquire)) {
		return;
	}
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

int ThemeStudio::sidebarGlassOpacityPercent() {
	ensureInitialized();
	auto &s = State();
	std::lock_guard lock(s.mutex);
	return s.sidebarGlassOpacityPercent;
}

void ThemeStudio::setSidebarGlassOpacityPercent(int percent) {
	ensureInitialized();
	const auto clamped = std::clamp(
		percent,
		kMinGlassOpacityPercent,
		kMaxGlassOpacityPercent);
	{
		auto &s = State();
		std::lock_guard lock(s.mutex);
		if (s.sidebarGlassOpacityPercent == clamped) {
			return;
		}
		s.sidebarGlassOpacityPercent = clamped;
		s.store.setValue(QString::fromUtf8(kKeySidebarGlassOpacity), clamped);
		s.store.sync();
	}
#if defined(SPARK_DESKTOP_BUILD)
	NotifyStudioChanged();
#endif // SPARK_DESKTOP_BUILD
}

int ThemeStudio::headerGlassOpacityPercent() {
	ensureInitialized();
	auto &s = State();
	std::lock_guard lock(s.mutex);
	return s.headerGlassOpacityPercent;
}

void ThemeStudio::setHeaderGlassOpacityPercent(int percent) {
	ensureInitialized();
	const auto clamped = std::clamp(
		percent,
		kMinGlassOpacityPercent,
		kMaxGlassOpacityPercent);
	{
		auto &s = State();
		std::lock_guard lock(s.mutex);
		if (s.headerGlassOpacityPercent == clamped) {
			return;
		}
		s.headerGlassOpacityPercent = clamped;
		s.store.setValue(QString::fromUtf8(kKeyHeaderGlassOpacity), clamped);
		s.store.sync();
	}
#if defined(SPARK_DESKTOP_BUILD)
	NotifyStudioChanged();
#endif // SPARK_DESKTOP_BUILD
}

int ThemeStudio::chatGlassOpacityPercent() {
	ensureInitialized();
	auto &s = State();
	std::lock_guard lock(s.mutex);
	return s.chatGlassOpacityPercent;
}

void ThemeStudio::setChatGlassOpacityPercent(int percent) {
	ensureInitialized();
	const auto clamped = std::clamp(
		percent,
		kMinGlassOpacityPercent,
		kMaxGlassOpacityPercent);
	{
		auto &s = State();
		std::lock_guard lock(s.mutex);
		if (s.chatGlassOpacityPercent == clamped) {
			return;
		}
		s.chatGlassOpacityPercent = clamped;
		s.store.setValue(QString::fromUtf8(kKeyChatGlassOpacity), clamped);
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
		bool applySurfaceGlassTint,
		ThemeSurfaceKind surface) {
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
		const auto opacityPercent = ResolveGlassOpacityForWidget(
			widget,
			topWin,
			offset,
			baseTintColor,
			surface);
		const auto alpha = std::clamp(opacityPercent * 255 / 100, 0, 255);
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

struct ThemePreset final {
	const char *en;
	const char *ru;
	const char *de;
	// Order matches UiElementColorRole 0..7:
	// SidebarBg, SidebarActiveBg, HeaderBg, ComposerBg,
	// IncomingBubbleBg, OutgoingBubbleBg, AccentColor, PrimaryTextFg
	std::array<uint32_t, kRoleCount> rgb;
};

constexpr std::array<ThemePreset, 6> kCuratedPresets = { {
	{
		"OLED Midnight",
		"OLED Полночь",
		"OLED Mitternacht",
		{
			0x000000u, // SidebarBg
			0x0E2433u, // SidebarActiveBg
			0x0A0B0Eu, // HeaderBg
			0x0A0B0Eu, // ComposerBg
			0x111318u, // IncomingBubbleBg
			0x0C334Au, // OutgoingBubbleBg
			0x38BDF8u, // AccentColor
			0xF1F5F9u, // PrimaryTextFg
		},
	},
	{
		"Discord Frost",
		"Discord Мороз",
		"Discord Frost",
		{
			0x2B2D31u, // SidebarBg
			0x404249u, // SidebarActiveBg
			0x1E1F22u, // HeaderBg
			0x383A40u, // ComposerBg
			0x313338u, // IncomingBubbleBg
			0x3B428Au, // OutgoingBubbleBg
			0x5865F2u, // AccentColor
			0xF2F3F5u, // PrimaryTextFg
		},
	},
	{
		"Catppuccin Mocha",
		"Catppuccin Мокко",
		"Catppuccin Mocha",
		{
			0x1E1E2Eu, // SidebarBg
			0x313244u, // SidebarActiveBg
			0x181825u, // HeaderBg
			0x181825u, // ComposerBg
			0x313244u, // IncomingBubbleBg
			0x453759u, // OutgoingBubbleBg
			0xCBA6F7u, // AccentColor
			0xCDD6F4u, // PrimaryTextFg
		},
	},
	{
		"Cyber Neon",
		"Кибер Неон",
		"Cyber Neon",
		{
			0x17112Eu, // SidebarBg
			0x2D1B54u, // SidebarActiveBg
			0x0D0A1Au, // HeaderBg
			0x17112Eu, // ComposerBg
			0x241747u, // IncomingBubbleBg
			0x4A154Bu, // OutgoingBubbleBg
			0xFF2E97u, // AccentColor
			0xF5F3FFu, // PrimaryTextFg
		},
	},
	{
		"Nord Glass",
		"Nord Стекло",
		"Nord Glas",
		{
			0x2E3440u, // SidebarBg
			0x434C5Eu, // SidebarActiveBg
			0x242933u, // HeaderBg
			0x2E3440u, // ComposerBg
			0x3B4252u, // IncomingBubbleBg
			0x354F61u, // OutgoingBubbleBg
			0x88C0D0u, // AccentColor
			0xECEFF4u, // PrimaryTextFg
		},
	},
	{
		"Rose Pine",
		"Rose Pine",
		"Rose Pine",
		{
			0x1F1D2Eu, // SidebarBg
			0x26233Au, // SidebarActiveBg
			0x191724u, // HeaderBg
			0x1F1D2Eu, // ComposerBg
			0x26233Au, // IncomingBubbleBg
			0x463345u, // OutgoingBubbleBg
			0xEBBCBAu, // AccentColor
			0xE0DEF4u, // PrimaryTextFg
		},
	},
} };

[[nodiscard]] QColor RgbHexColor(uint32_t rgb) {
	return QColor(
		int((rgb >> 16) & 0xFFu),
		int((rgb >> 8) & 0xFFu),
		int(rgb & 0xFFu));
}

[[nodiscard]] bool IsPresetActive(const ThemePreset &preset) {
	if (!ThemeStudio::customColorsEnabled()) {
		return false;
	}
	for (auto i = 0; i < kRoleCount; ++i) {
		const auto current = ThemeStudio::elementColor(RoleFromIndex(i));
		if (!current || !current->isValid()) {
			return false;
		}
		const auto expected = RgbHexColor(preset.rgb[i]);
		if (current->rgb() != expected.rgb()) {
			return false;
		}
	}
	return true;
}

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
	const auto originalCustom = ThemeStudio::elementColor(role);
	const auto originalCustomEnabled = ThemeStudio::customColorsEnabled();
	const auto initialColor = (originalCustom && originalCustom->isValid())
		? *originalCustom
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

			const auto settled = std::make_shared<bool>(false);
			const auto pendingPreview = std::make_shared<QColor>();
			const auto lastPreviewMs = std::make_shared<crl::time>(0);
			const auto previewTimer = ::Ui::CreateChild<QTimer>(editor);
			previewTimer->setSingleShot(true);

			const auto applyPreviewNow = [=](const QColor &c) {
				if (*settled || !c.isValid()) {
					return;
				}
				*lastPreviewMs = crl::now();
				PreviewElementColorLive(role, c, true);
			};

			QObject::connect(previewTimer, &QTimer::timeout, [=] {
				if (!*settled && pendingPreview->isValid()) {
					applyPreviewNow(*pendingPreview);
				}
			});

			// Live preview behind the modal while dragging / editing color.
			editor->colorValue(
			) | rpl::skip(1) | rpl::on_next([=](const QColor &liveColor) {
				if (*settled || !liveColor.isValid()) {
					return;
				}
				*pendingPreview = liveColor;
				const auto now = crl::now();
				if (now - *lastPreviewMs >= kLiveColorPreviewIntervalMs) {
					previewTimer->stop();
					applyPreviewNow(liveColor);
				} else if (!previewTimer->isActive()) {
					previewTimer->start(int(kLiveColorPreviewIntervalMs));
				}
			}, editor->lifetime());

			const auto revertIfUnsettled = [=] {
				if (*settled) {
					return;
				}
				*settled = true;
				PreviewElementColorLive(role, originalCustom, originalCustomEnabled);
			};

			colorBox->boxClosing(
			) | rpl::on_next([=] {
				previewTimer->stop();
				revertIfUnsettled();
			}, colorBox->lifetime());

			colorBox->lifetime().add([=] {
				revertIfUnsettled();
			});

			const auto apply = [=] {
				*settled = true;
				previewTimer->stop();
				CommitElementColorState(role, editor->color(), true);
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
				previewTimer->stop();
				revertIfUnsettled();
				colorBox->closeBox();
			});
			colorBox->addLeftButton(
				Spark::TrValue(
					"Reset This Element",
					"Сбросить элемент",
					"Element zurücksetzen"),
				[=] {
					*settled = true;
					previewTimer->stop();
					CommitElementColorState(
						role,
						std::nullopt,
						originalCustomEnabled);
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

			// ---- Section 1: Quick Theme Presets & Magic Palette ----
			::Ui::AddSubsectionTitle(
				container,
				Spark::TrValue(
					"Quick Theme Presets",
					"Быстрые пресеты тем",
					"Schnelle Design-Vorlagen"));

			{
				constexpr int kCardHeight = 52;
				constexpr int kGapX = 8;
				constexpr int kGapY = 8;
				constexpr int kRows = 3;
				constexpr int kGridHeight = kRows * kCardHeight + (kRows - 1) * kGapY;

				const auto grid = container->add(
					object_ptr<::Ui::RpWidget>(container),
					st::boxRowPadding + QMargins(0, 4, 0, 6));
				grid->setMinimumHeight(kGridHeight);
				grid->resize(st::boxWideWidth, kGridHeight);

				auto cards = std::make_shared<std::array<::Ui::AbstractButton*, 6>>();
				for (int i = 0; i < 6; ++i) {
					const auto &preset = kCuratedPresets[i];
					const auto card = ::Ui::CreateChild<::Ui::AbstractButton>(grid);
					card->setPointerCursor(true);
					(*cards)[i] = card;

					card->setClickedCallback([=, preset = preset] {
						std::array<std::optional<QColor>, kRoleCount> batch;
						for (auto r = 0; r < kRoleCount; ++r) {
							batch[r] = RgbHexColor(preset.rgb[r]);
						}
						ApplyPaletteBatch(batch, true);
						ShowStudioToast(
							controller,
							container.get(),
							Spark::Tr(
								"Applied preset: %1",
								"Применён пресет: %1",
								"Vorlage angewendet: %1").arg(
									Spark::Tr(preset.en, preset.ru, preset.de)));
					});

					ThemeStudio::studioChanged(
					) | rpl::on_next([=] {
						card->update();
					}, card->lifetime());

					card->paintRequest(
					) | rpl::on_next([=, preset = preset](QRect) {
						Painter p(card);
						auto hq = PainterHighQualityEnabler(p);
						const auto bounds = card->rect();
						const auto active = IsPresetActive(preset);
						const auto over = card->isOver() || card->isDown();

						const auto accent = RgbHexColor(
							preset.rgb[RoleIndex(UiElementColorRole::AccentColor)]);
						QColor bg = st::windowBgOver->c;
						if (over) {
							bg = DeriveHoverColor(bg);
						}

						p.setPen(Qt::NoPen);
						p.setBrush(bg);
						p.drawRoundedRect(bounds, st::roundRadiusLarge, st::roundRadiusLarge);

						const auto borderColor = active
							? accent
							: (over ? st::windowActiveTextFg->c : st::windowShadowFg->c);
						p.setPen(QPen(borderColor, active ? 1.75 : 1.0));
						p.setBrush(Qt::NoBrush);
						p.drawRoundedRect(
							QRectF(bounds).adjusted(0.75, 0.75, -0.75, -0.75),
							st::roundRadiusLarge,
							st::roundRadiusLarge);

						// Title row
						const auto titleText = Spark::Tr(preset.en, preset.ru, preset.de);
						p.setFont(active ? st::normalFont->bold() : st::normalFont);
						p.setPen(active ? st::windowActiveTextFg : st::windowFg);
						p.drawText(
							QRect(10, 6, bounds.width() - 20, 20),
							Qt::AlignLeft | Qt::AlignVCenter,
							st::normalFont->elided(titleText, bounds.width() - 20));

						// 4 harmonious preview dots: Header, Sidebar, Outgoing, Accent
						const std::array<uint32_t, 4> dots = {
							preset.rgb[RoleIndex(UiElementColorRole::HeaderBg)],
							preset.rgb[RoleIndex(UiElementColorRole::SidebarBg)],
							preset.rgb[RoleIndex(UiElementColorRole::OutgoingBubbleBg)],
							preset.rgb[RoleIndex(UiElementColorRole::AccentColor)],
						};
						constexpr int kDotSize = 13;
						constexpr int kDotGap = 5;
						int dx = 10;
						const int dy = bounds.height() - kDotSize - 8;
						for (const auto rgb : dots) {
							const QRect dotRect(dx, dy, kDotSize, kDotSize);
							p.setPen(QPen(st::windowShadowFg->c, 0.8));
							p.setBrush(RgbHexColor(rgb));
							p.drawEllipse(dotRect);
							dx += kDotSize + kDotGap;
						}
					}, card->lifetime());
				}

				grid->widthValue(
				) | rpl::on_next([=](int w) {
					const auto colW = std::max(80, (w - kGapX) / 2);
					for (int i = 0; i < 6; ++i) {
						const int col = i % 2;
						const int row = i / 2;
						(*cards)[i]->setGeometry(
							col * (colW + kGapX),
							row * (kCardHeight + kGapY),
							colW,
							kCardHeight);
					}
				}, grid->lifetime());
			}

			// Magic Palette button (Auto-extract harmonious palette from wallpaper)
			{
				const auto magicBtn = ::Settings::AddButtonWithIcon(
					container,
					Spark::TrValue(
						"✨ Auto-Palette from Wallpaper",
						"✨ Авто-палитра из обоев",
						"✨ Auto-Palette aus Hintergrund"),
					st::settingsButtonLight,
					{ &st::menuIconPalette });

				const auto syncMagicBtn = [=] {
					const auto ready = HasLoadedWallpaperFrame();
					magicBtn->setDisabled(!ready);
					magicBtn->setPointerCursor(ready);
					magicBtn->setColorOverride(ready
						? std::optional<QColor>()
						: std::optional<QColor>(st::windowSubTextFg->c));
				};
				syncMagicBtn();
				ThemeStudio::studioChanged(
				) | rpl::on_next(syncMagicBtn, magicBtn->lifetime());

				magicBtn->setClickedCallback([=] {
					const QImage frame = AcquireCurrentWallpaperSourceImage();
					if (frame.isNull()) {
						ShowStudioToast(
							controller,
							container.get(),
							Spark::Tr(
								"Load a wallpaper image, GIF, or video first.",
								"Сначала выберите обои (фото, GIF или видео).",
								"Laden Sie zuerst ein Bild-, GIF- oder Video-Hintergrundbild."));
						return;
					}
					const auto extracted = ExtractMagicPalette(frame);
					if (!extracted) {
						ShowStudioToast(
							controller,
							container.get(),
							Spark::Tr(
								"Could not extract palette from wallpaper.",
								"Не удалось извлечь палитру из обоев.",
								"Palette konnte nicht aus dem Hintergrund extrahiert werden."));
						return;
					}
					ApplyPaletteBatch(*extracted, true);
					ShowStudioToast(
						controller,
						container.get(),
						Spark::Tr(
							"Magic palette applied from current wallpaper!",
							"Палитра автоматически подобрана под текущие обои!",
							"Magische Palette aus aktuellem Hintergrund angewendet!"));
				});
			}

			// Reset Palette to Default button
			::Settings::AddButtonWithIcon(
				container,
				Spark::TrValue(
					"Reset Palette to Default",
					"Сбросить палитру по умолчанию",
					"Palette auf Standard zurücksetzen"),
				st::settingsButton,
				{ &st::menuIconRestore }
			)->setClickedCallback([=] {
				std::array<std::optional<QColor>, kRoleCount> empty{};
				ApplyPaletteBatch(empty, false);
				ShowStudioToast(
					controller,
					container.get(),
					Spark::Tr(
						"Palette reset to theme default.",
						"Палитра сброшена к стандартной.",
						"Palette auf Standard zurückgesetzt."));
			});

			// ---- Section 2: Whole-App Wallpaper (Image / GIF / Video) ----
			::Ui::AddSkip(container);
			::Ui::AddDivider(container);
			::Ui::AddSkip(container);

			::Ui::AddSubsectionTitle(
				container,
				Spark::TrValue(
					"Whole-App Wallpaper (Image / GIF / Video)",
					"Общие обои приложения (Фото / GIF / Видео)",
					"App-weiter Hintergrund (Bild / GIF / Video)"));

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
								"Choose an image, animated GIF, or video first.",
								"Сначала выберите изображение, GIF или видео.",
								"Wählen Sie zuerst ein Bild, GIF oder Video."));
					}
					ThemeStudio::setWallpaperEnabled(v);
				}, wallpaperToggle->lifetime());
			}

			// Live miniature preview widget reflecting per-surface glass opacities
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

					// Miniature Discord-style UI glass overlay mockup using independent surface opacities
					const auto sidebarAlpha = std::clamp(
						ThemeStudio::sidebarGlassOpacityPercent() * 255 / 100,
						0,
						255);
					const auto headerAlpha = std::clamp(
						ThemeStudio::headerGlassOpacityPercent() * 255 / 100,
						0,
						255);
					const auto chatAlpha = std::clamp(
						ThemeStudio::chatGlassOpacityPercent() * 255 / 100,
						0,
						255);

					const auto railRect = QRect(0, 0, 28, bounds.height());
					const auto sidebarRect = QRect(28, 0, 108, bounds.height());
					const auto headerRect = QRect(136, 0, bounds.width() - 136, 26);
					const auto chatRect = QRect(136, 26, bounds.width() - 136, bounds.height() - 52);

					const auto railCol = st::sideBarBg->c;
					p.fillRect(
						railRect,
						QColor(railCol.red(), railCol.green(), railCol.blue(), sidebarAlpha));
					const auto sideCol = st::dialogsBg->c;
					p.fillRect(
						sidebarRect,
						QColor(sideCol.red(), sideCol.green(), sideCol.blue(), sidebarAlpha));
					const auto hdrCol = st::topBarBg->c;
					p.fillRect(
						headerRect,
						QColor(hdrCol.red(), hdrCol.green(), hdrCol.blue(), headerAlpha));
					const auto chatCol = st::windowBg->c;
					p.fillRect(
						chatRect,
						QColor(chatCol.red(), chatCol.green(), chatCol.blue(), chatAlpha));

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
						QColor(compCol.red(), compCol.green(), compCol.blue(), headerAlpha));

					// Subtle media type badge when live video/GIF is active
					if (ThemeStudio::hasActiveWallpaper()) {
						const auto currentPath = ThemeStudio::wallpaperPath();
						QString badge;
						if (IsVideoWallpaperPath(currentPath)) {
							badge = Spark::Tr("LIVE VIDEO", "ВИДЕО", "LIVE-VIDEO");
						} else if (currentPath.endsWith(QStringLiteral(".gif"), Qt::CaseInsensitive)) {
							badge = QStringLiteral("GIF");
						}
						if (!badge.isEmpty()) {
							p.setFont(st::normalFont);
							const auto textW = st::normalFont->width(badge) + 14;
							const QRect badgeRect(bounds.width() - textW - 8, 4, textW, 18);
							p.setPen(Qt::NoPen);
							p.setBrush(QColor(0, 0, 0, 150));
							p.drawRoundedRect(badgeRect, 5, 5);
							p.setPen(Qt::white);
							p.drawText(badgeRect, Qt::AlignCenter, badge);
						}
					} else {
						p.setPen(st::windowSubTextFg);
						p.setFont(st::normalFont);
						const auto msg = ThemeStudio::wallpaperPath().isEmpty()
							? Spark::Tr(
								"No image, GIF, or video selected",
								"Изображение, GIF или видео не выбраны",
								"Kein Bild, GIF oder Video ausgewählt")
							: Spark::Tr(
								"Wallpaper disabled (toggle above to preview)",
								"Обои отключены (включите выше)",
								"Hintergrund deaktiviert (oben aktivieren)");
						p.drawText(
							chatRect,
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

			// File path status + choose / clear buttons (Image, GIF, MP4, WebM, MKV)
			{
				const auto pathLabel = ::Settings::AddButtonWithLabel(
					container,
					Spark::TrValue(
						"Choose Image, GIF or Video...",
						"Выбрать фото, GIF или видео...",
						"Bild, GIF oder Video wählen..."),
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
							"Choose Whole-App Wallpaper (Image, GIF or Video)",
							"Выберите обои приложения (Фото, GIF или Видео)",
							"App-Hintergrund wählen (Bild, GIF oder Video)"),
						Spark::Tr(
							"Images, GIFs & Videos (*.png *.jpg *.jpeg *.webp *.bmp *.gif *.mp4 *.webm *.mkv);;All Files (*.*)",
							"Фото, GIF и видео (*.png *.jpg *.jpeg *.webp *.bmp *.gif *.mp4 *.webm *.mkv);;Все файлы (*.*)",
							"Bilder, GIFs & Videos (*.png *.jpg *.jpeg *.webp *.bmp *.gif *.mp4 *.webm *.mkv);;Alle Dateien (*.*)"),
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

			// Wallpaper sliders: Dimming, Blur, and 3 Independent Surface Glass Opacities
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
					"Sidebar Glass Opacity",
					"Плотность стекла списка чатов",
					"Seitenleisten-Glas-Deckkraft"),
				kMinGlassOpacityPercent,
				kMaxGlassOpacityPercent,
				QStringLiteral("%"),
				[] { return ThemeStudio::sidebarGlassOpacityPercent(); },
				[](int v) { ThemeStudio::setSidebarGlassOpacityPercent(v); });

			addPercentSlider(
				Spark::TrValue(
					"Header Glass Opacity",
					"Плотность стекла верхней панели",
					"Kopfzeilen-Glas-Deckkraft"),
				kMinGlassOpacityPercent,
				kMaxGlassOpacityPercent,
				QStringLiteral("%"),
				[] { return ThemeStudio::headerGlassOpacityPercent(); },
				[](int v) { ThemeStudio::setHeaderGlassOpacityPercent(v); });

			addPercentSlider(
				Spark::TrValue(
					"Chat Area Glass Opacity",
					"Плотность стекла области чата",
					"Chatbereich-Glas-Deckkraft"),
				kMinGlassOpacityPercent,
				kMaxGlassOpacityPercent,
				QStringLiteral("%"),
				[] { return ThemeStudio::chatGlassOpacityPercent(); },
				[](int v) { ThemeStudio::setChatGlassOpacityPercent(v); });

			// ---- Section 3: Per-Element UI Colors ----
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

			// ---- Section 4: Export & Import Theme (.sparktheme.json) ----
			::Ui::AddSkip(container);
			::Ui::AddDivider(container);
			::Ui::AddSkip(container);

			::Ui::AddSubsectionTitle(
				container,
				Spark::TrValue(
					"Export & Import Theme",
					"Экспорт и импорт темы",
					"Design exportieren & importieren"));

			::Settings::AddButtonWithIcon(
				container,
				Spark::TrValue(
					"Export Theme (.sparktheme.json)",
					"Экспорт темы (.sparktheme.json)",
					"Design exportieren (.sparktheme.json)"),
				st::settingsButtonLight,
				{ &st::menuIconExportTheme }
			)->setClickedCallback([=] {
				::FileDialog::GetWritePath(
					QPointer<QWidget>(box.get()),
					Spark::Tr(
						"Export Spark Theme",
						"Экспорт темы Spark",
						"Spark-Design exportieren"),
					Spark::Tr(
						"Spark Theme (*.sparktheme.json);;JSON (*.json);;",
						"Тема Spark (*.sparktheme.json);;JSON (*.json);;",
						"Spark-Design (*.sparktheme.json);;JSON (*.json);;")
						+ ::FileDialog::AllFilesFilter(),
					filedialogDefaultName(
						u"spark_theme"_q,
						u".sparktheme.json"_q),
					crl::guard(box, [=](QString &&path) {
						if (path.isEmpty()) {
							return;
						}
						const auto jsonBytes = ExportThemeToJsonBytes();
						QSaveFile outFile(path);
						if (!outFile.open(QIODevice::WriteOnly | QIODevice::Truncate)
							|| outFile.write(jsonBytes) != jsonBytes.size()
							|| !outFile.commit()) {
							ShowStudioToast(
								controller,
								container.get(),
								Spark::Tr(
									"Failed to export theme file.",
									"Не удалось сохранить файл темы.",
									"Designdatei konnte nicht exportiert werden."));
							return;
						}
						ShowStudioToast(
							controller,
							container.get(),
							Spark::Tr(
								"Theme exported to %1.",
								"Тема экспортирована в %1.",
								"Design exportiert nach %1.").arg(
									QFileInfo(path).fileName()));
					}));
			});

			::Settings::AddButtonWithIcon(
				container,
				Spark::TrValue(
					"Import Theme (.sparktheme.json)",
					"Импорт темы (.sparktheme.json)",
					"Design importieren (.sparktheme.json)"),
				st::settingsButton,
				{ &st::menuIconImportTheme }
			)->setClickedCallback([=] {
				::FileDialog::GetOpenPath(
					QPointer<QWidget>(box.get()),
					Spark::Tr(
						"Import Spark Theme",
						"Импорт темы Spark",
						"Spark-Design importieren"),
					Spark::Tr(
						"Spark Theme (*.sparktheme.json);;JSON (*.json);;",
						"Тема Spark (*.sparktheme.json);;JSON (*.json);;",
						"Spark-Design (*.sparktheme.json);;JSON (*.json);;")
						+ ::FileDialog::AllFilesFilter(),
					crl::guard(box, [=](::FileDialog::OpenResult &&result) {
						QByteArray bytes = result.remoteContent;
						if (bytes.isEmpty()
							&& !result.paths.isEmpty()
							&& !result.paths.front().isEmpty()) {
							QFile inFile(result.paths.front());
							if (inFile.open(QIODevice::ReadOnly)) {
								bytes = inFile.readAll();
							}
						}
						if (bytes.isEmpty()) {
							ShowStudioToast(
								controller,
								container.get(),
								Spark::Tr(
									"Could not read selected theme file.",
									"Не удалось прочитать выбранный файл темы.",
									"Ausgewählte Designdatei konnte nicht gelesen werden."));
							return;
						}
						QString note;
						ImportThemeFromJsonBytes(bytes, &note);
						if (!note.isEmpty()) {
							ShowStudioToast(controller, container.get(), note);
						}
					}));
			});
		}));
}

} // namespace Ui
#endif // SPARK_DESKTOP_BUILD
} // namespace Spark
