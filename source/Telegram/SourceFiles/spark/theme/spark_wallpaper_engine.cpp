// Spark Desktop - Crash-safe wallpaper engine (FFmpeg off-thread animated decoder,
// pre-decode validation caps, and two-phase startup crash-sentinel).
#include "spark/theme/spark_wallpaper_engine.h"

#include "spark/spark_i18n.h"
#include "spark/spark_settings.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QDateTime>
#include <QtCore/QEvent>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QPointer>
#include <QtCore/QSettings>
#include <QtCore/QStringList>
#include <QtCore/QThread>
#include <QtCore/QTimer>
#include <QtGui/QImage>
#include <QtGui/QImageReader>
#include <QtGui/QPainter>
#include <QtGui/QPixmap>
#include <QtGui/QTransform>
#include <QtWidgets/QApplication>
#include <QtWidgets/QWidget>

#include <rpl/event_stream.h>
#include <rpl/rpl.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <thread>
#include <utility>

#if defined(SPARK_DESKTOP_BUILD)
#include "core/application.h"
#include "ffmpeg/ffmpeg_bytes_io_wrap.h"
#include "ffmpeg/ffmpeg_utility.h"
#include "mainwindow.h"
#include "ui/image/image_prepare.h"
#include "ui/layers/box_content.h"
#include "ui/layers/layer_widget.h"
#include "ui/toast/toast.h"
#include "window/window_controller.h"

#include <QtGui/QGuiApplication>

#include <crl/crl_on_main.h>
#endif // SPARK_DESKTOP_BUILD

namespace Spark {
namespace {

constexpr auto kSettingsGroup = "SparkDesktop";
constexpr auto kKeyWallpaperEnabled = "Theme.WallpaperEnabled";
constexpr auto kKeyWallpaperPath = "Theme.WallpaperPath";
constexpr auto kKeyWallpaperDim = "Theme.WallpaperDim";
constexpr auto kKeyWallpaperBlur = "Theme.WallpaperBlur";
constexpr auto kKeyWallpaperFitMode = "Theme.WallpaperFitMode";
constexpr auto kKeyWallpaperAspect = "Theme.WallpaperAspect";
constexpr auto kKeyWallpaperScope = "Theme.WallpaperScope";
constexpr auto kKeyWallpaperZoom = "Theme.WallpaperZoom";
constexpr auto kKeyWallpaperOffsetX = "Theme.WallpaperOffsetX";
constexpr auto kKeyWallpaperOffsetY = "Theme.WallpaperOffsetY";
constexpr auto kKeyWallpaperAmbientMargins = "Theme.WallpaperAmbientMargins";
constexpr auto kKeyLoadPending = "Theme.WallpaperLoadPending";
constexpr auto kKeyPendingPath = "Theme.WallpaperPendingPath";
constexpr auto kKeyQuarantine = "Theme.WallpaperQuarantine";

constexpr int kDefaultDimPercent = 35;
constexpr int kDefaultBlurRadius = 0;
constexpr int kMinDimPercent = 0;
constexpr int kMaxDimPercent = 90;
constexpr int kMinBlurRadius = 0;
constexpr int kMaxBlurRadius = 30;
constexpr int kMinZoomPercent = 50;
constexpr int kMaxZoomPercent = 200;
constexpr int kDefaultZoomPercent = 100;
constexpr int kMinOffsetPercent = -100;
constexpr int kMaxOffsetPercent = 100;
constexpr int kStaticAllocLimitMb = 128;
constexpr int kHealthyTickClearMs = 3000;

struct WallpaperFramingParams final {
	WallpaperFitMode fitMode = WallpaperFitMode::AdaptiveSharp;
	WallpaperAspectPreset aspect = WallpaperAspectPreset::Auto;
	int zoomPercent = kDefaultZoomPercent;
	int offsetXPercent = 0;
	int offsetYPercent = 0;
	bool ambientMargins = true;

	bool operator==(const WallpaperFramingParams &o) const = default;
};

[[nodiscard]] WallpaperFitMode ClampFitMode(int raw) {
	return static_cast<WallpaperFitMode>(std::clamp(raw, 0, 4));
}

[[nodiscard]] WallpaperAspectPreset ClampAspectPreset(int raw) {
	return static_cast<WallpaperAspectPreset>(std::clamp(raw, 0, 5));
}

[[nodiscard]] WallpaperScope ClampScope(int raw) {
	return static_cast<WallpaperScope>(std::clamp(raw, 0, 1));
}

[[nodiscard]] double AspectRatioForPreset(WallpaperAspectPreset preset) {
	switch (preset) {
	case WallpaperAspectPreset::Auto: return 0.0;
	case WallpaperAspectPreset::Ratio16x9: return 16.0 / 9.0;
	case WallpaperAspectPreset::Ratio16x10: return 16.0 / 10.0;
	case WallpaperAspectPreset::Ratio4x3: return 4.0 / 3.0;
	case WallpaperAspectPreset::Ratio1x1: return 1.0;
	case WallpaperAspectPreset::Ratio9x16: return 9.0 / 16.0;
	}
	return 0.0;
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

[[nodiscard]] bool IsMainGuiThread() {
	const auto *app = QCoreApplication::instance();
	return app && (QThread::currentThread() == app->thread());
}

[[nodiscard]] QString FileFingerprint(const QString &path) {
	const QFileInfo fi(path);
	if (!fi.exists()) {
		return path;
	}
	return QStringLiteral("%1|%2|%3")
		.arg(fi.absoluteFilePath())
		.arg(fi.size())
		.arg(fi.lastModified().toSecsSinceEpoch());
}

[[nodiscard]] bool HasVideoExtension(const QString &path) {
	return path.endsWith(QStringLiteral(".mp4"), Qt::CaseInsensitive)
		|| path.endsWith(QStringLiteral(".webm"), Qt::CaseInsensitive)
		|| path.endsWith(QStringLiteral(".mkv"), Qt::CaseInsensitive);
}

[[nodiscard]] bool HasAnimatedImageExtension(const QString &path) {
	return path.endsWith(QStringLiteral(".gif"), Qt::CaseInsensitive)
		|| path.endsWith(QStringLiteral(".apng"), Qt::CaseInsensitive);
}

[[nodiscard]] bool LooksLikeAnimatedFormat(const QString &path) {
	if (HasVideoExtension(path) || HasAnimatedImageExtension(path)) {
		return true;
	}
	QImageReader reader(path);
	const auto fmt = reader.format().toLower();
	if (fmt == "gif" || fmt == "apng") {
		return true;
	}
	if (reader.supportsAnimation() && reader.imageCount() > 1) {
		return true;
	}
	return false;
}

#if defined(SPARK_DESKTOP_BUILD)

[[nodiscard]] QRect ComputeAspectFrameRect(
		const QSize &targetSize,
		WallpaperAspectPreset preset) {
	const double ratio = AspectRatioForPreset(preset);
	const int tw = targetSize.width();
	const int th = targetSize.height();
	if (ratio <= 0.0 || tw <= 0 || th <= 0) {
		return QRect(0, 0, tw, th);
	}
	const double curRatio = double(tw) / double(th);
	int fw = tw;
	int fh = th;
	if (curRatio > ratio) {
		fw = std::clamp(int(std::lround(th * ratio)), 1, tw);
	} else {
		fh = std::clamp(int(std::lround(tw / ratio)), 1, th);
	}
	return QRect((tw - fw) / 2, (th - fh) / 2, fw, fh);
}

[[nodiscard]] QPixmap BuildProcessedPixmap(
		const QImage &sourceFrame,
		const QSize &logicalWinSize,
		qreal dpr,
		int blurRadius,
		int dimPercent,
		const WallpaperFramingParams &framing,
		bool assumeOpaque = false,
		bool fastAnimatedMode = false) {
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

	const QRect frameRect = ComputeAspectFrameRect(targetSize, framing.aspect);
	const double fw = std::max(1, frameRect.width());
	const double fh = std::max(1, frameRect.height());
	const double sw = std::max(1, srcSize.width());
	const double sh = std::max(1, srcSize.height());
	const double zoom = std::clamp(framing.zoomPercent, kMinZoomPercent, kMaxZoomPercent) / 100.0;
	const double ox = std::clamp(framing.offsetXPercent, kMinOffsetPercent, kMaxOffsetPercent) / 100.0;
	const double oy = std::clamp(framing.offsetYPercent, kMinOffsetPercent, kMaxOffsetPercent) / 100.0;

	int drawW = int(std::lround(fw * zoom));
	int drawH = int(std::lround(fh * zoom));
	if (framing.fitMode != WallpaperFitMode::Stretch) {
		const double coverScale = std::max(fw / sw, fh / sh);
		const double containScale = std::min(fw / sw, fh / sh);
		double baseScale = coverScale;
		switch (framing.fitMode) {
		case WallpaperFitMode::Cover:
			baseScale = coverScale;
			break;
		case WallpaperFitMode::Contain:
			baseScale = containScale;
			break;
		case WallpaperFitMode::AdaptiveSharp: {
			constexpr double kMaxSharpUpscale = 1.25;
			if (coverScale <= kMaxSharpUpscale) {
				baseScale = coverScale;
			} else {
				baseScale = std::min(coverScale, std::max(containScale, kMaxSharpUpscale));
			}
			break;
		}
		case WallpaperFitMode::NativePixel:
			baseScale = std::min(1.0, containScale);
			break;
		case WallpaperFitMode::Stretch:
			break;
		}
		const double finalScale = std::max(0.05, baseScale * zoom);
		drawW = std::max(1, int(std::lround(sw * finalScale)));
		drawH = std::max(1, int(std::lround(sh * finalScale)));
	}

	const auto computeAxisPos = [](int frameStart, int frameSpan, int drawSpan, double offset) {
		const double centerStart = frameStart + (frameSpan - drawSpan) * 0.5;
		const double delta = (drawSpan > frameSpan)
			? -offset * ((drawSpan - frameSpan) * 0.5)
			: offset * ((frameSpan - drawSpan) * 0.5);
		return int(std::lround(centerStart + delta));
	};
	const QRect drawRect(
		computeAxisPos(frameRect.x(), frameRect.width(), drawW, ox),
		computeAxisPos(frameRect.y(), frameRect.height(), drawH, oy),
		drawW,
		drawH);

	const bool coversAll = (frameRect == QRect(QPoint(0, 0), targetSize))
		&& drawRect.contains(QRect(QPoint(0, 0), targetSize));

	const auto transformMode = (fastAnimatedMode && blurRadius > 0)
		? Qt::FastTransformation
		: Qt::SmoothTransformation;

	QImage working;
	if (coversAll && assumeOpaque) {
		QImage scaled = (srcSize == drawRect.size())
			? sourceFrame
			: sourceFrame.scaled(drawRect.size(), Qt::IgnoreAspectRatio, transformMode);
		const QRect crop(
			std::clamp(-drawRect.x(), 0, std::max(0, scaled.width() - targetW)),
			std::clamp(-drawRect.y(), 0, std::max(0, scaled.height() - targetH)),
			std::min(targetW, scaled.width()),
			std::min(targetH, scaled.height()));
		working = (crop.size() == scaled.size() && crop.topLeft().isNull())
			? std::move(scaled)
			: scaled.copy(crop);
		if (working.size() != targetSize) {
			QImage padded(targetSize, QImage::Format_RGB32);
			padded.fill(QColor(14, 16, 21));
			QPainter cp(&padded);
			cp.drawImage(0, 0, working);
			cp.end();
			working = std::move(padded);
		} else if (working.format() == QImage::Format_ARGB32_Premultiplied) {
			if (working.isDetached()) {
				working.reinterpretAsFormat(QImage::Format_RGB32);
			} else {
				working = working.convertToFormat(QImage::Format_RGB32);
			}
		} else if (working.format() != QImage::Format_RGB32) {
			working = std::move(working).convertToFormat(QImage::Format_RGB32);
		}
	} else {
		working = QImage(targetSize, QImage::Format_RGB32);
		working.fill(QColor(14, 16, 21));
		QPainter cp(&working);
		cp.setRenderHint(QPainter::SmoothPixmapTransform, true);

		if (!coversAll && framing.ambientMargins) {
			const int ambW = std::max(24, targetW / 16);
			const int ambH = std::max(24, targetH / 16);
			QImage amb = sourceFrame.scaled(
				QSize(ambW, ambH),
				Qt::KeepAspectRatioByExpanding,
				Qt::FastTransformation);
			if (amb.width() > ambW || amb.height() > ambH) {
				amb = amb.copy(
					(amb.width() - ambW) / 2,
					(amb.height() - ambH) / 2,
					ambW,
					ambH);
			}
			if (amb.format() != QImage::Format_ARGB32_Premultiplied) {
				amb = std::move(amb).convertToFormat(QImage::Format_ARGB32_Premultiplied);
			}
			auto blurredAmb = Images::BlurLargeImage(std::move(amb), 5);
			cp.drawImage(working.rect(), blurredAmb);
			cp.fillRect(working.rect(), QColor(8, 10, 14, 138));
		}

		cp.setClipRect(frameRect);
		const QImage scaled = (srcSize == drawRect.size())
			? sourceFrame
			: sourceFrame.scaled(drawRect.size(), Qt::IgnoreAspectRatio, transformMode);
		cp.drawImage(drawRect.topLeft(), scaled);
		cp.end();
	}

	if (blurRadius > 0) {
		const auto downscale = fastAnimatedMode
			? 4
			: ((blurRadius >= 12) ? 4 : 2);
		const auto smallW = std::max(16, targetW / downscale);
		const auto smallH = std::max(16, targetH / downscale);
		const auto smallRadius = std::max(
			1,
			int(std::lround((blurRadius * safeDpr) / downscale)));
		auto small = working.scaled(
			QSize(smallW, smallH),
			Qt::IgnoreAspectRatio,
			fastAnimatedMode ? Qt::FastTransformation : Qt::SmoothTransformation);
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

void RepaintOpaqueWallpaperSurfaces(QWidget *root) {
	if (!root || !root->isVisible()) {
		return;
	}
	// Never wake modal overlays/Settings dialogs on video frames; they render opaque ElevatedSurfaceBg.
	if (!root->property("sparkDockedSidebar").toBool()
		&& (root->property("sparkModalLayer").toBool()
			|| dynamic_cast<::Ui::LayerStackWidget*>(root) != nullptr
			|| dynamic_cast<::Ui::BoxContent*>(root) != nullptr
			|| dynamic_cast<::Ui::LayerWidget*>(root) != nullptr)) {
		return;
	}
	root->update();
	for (QObject *childObj : root->children()) {
		if (auto *child = qobject_cast<QWidget*>(childObj)) {
			if (child->isVisible() && !child->isWindow()) {
				RepaintOpaqueWallpaperSurfaces(child);
			}
		}
	}
}

void UpdateAllWindows() {
	if (!IsMainGuiThread() || !Core::IsAppLaunched()) {
		return;
	}
	Core::App().enumerateWindows([](not_null<Window::Controller*> window) {
		const auto widget = window->widget();
		if (!widget || !widget->isVisible() || widget->isMinimized()) {
			return;
		}
		if (const auto body = widget->bodyWidget()) {
			RepaintOpaqueWallpaperSurfaces(body);
		}
		widget->update();
	});
}

// Synchronous bounded probe of animated GIF/WebP/APNG/video frame 0 via FFmpeg
// before committing settings. Rejects oversized/corrupt/undecodable media upfront.
[[nodiscard]] WallpaperValidationResult ProbeAnimatedWithFfmpeg(
		const QString &path,
		qint64 fileBytes) {
	WallpaperValidationResult res;
	res.isAnimatedOrVideo = true;
	res.fileBytes = fileBytes;

	FFmpeg::ReadFileWrap wrap;
	wrap.file.setFileName(path);
	if (!wrap.file.open(QIODevice::ReadOnly)) {
		res.error = WallpaperValidationError::CorruptOrUnreadable;
		res.message = Spark::Tr(
			"Could not open media file for reading.",
			"Не удалось открыть медиафайл для чтения.",
			"Mediendatei konnte nicht zum Lesen geöffnet werden.");
		return res;
	}

	auto fmt = FFmpeg::MakeFormatPointer(
		&wrap,
		&FFmpeg::ReadFileWrap::Read,
		nullptr,
		&FFmpeg::ReadFileWrap::Seek);
	if (!fmt || avformat_find_stream_info(fmt.get(), nullptr) < 0) {
		res.error = WallpaperValidationError::UnsupportedFormat;
		res.message = Spark::Tr(
			"Unsupported or corrupted animated/video wallpaper format.",
			"Неподдерживаемый или повреждённый формат анимации/видео.",
			"Nicht unterstütztes oder beschädigtes Animations-/Videoformat.");
		return res;
	}

	const int vIdx = av_find_best_stream(
		fmt.get(),
		AVMEDIA_TYPE_VIDEO,
		-1,
		-1,
		nullptr,
		0);
	if (vIdx < 0 || !fmt->streams[vIdx] || !fmt->streams[vIdx]->codecpar) {
		res.error = WallpaperValidationError::UnsupportedFormat;
		res.message = Spark::Tr(
			"File does not contain a readable video or animation stream.",
			"Файл не содержит читаемого видео- или анимационного потока.",
			"Datei enthält keinen lesbaren Video- oder Animationsstream.");
		return res;
	}

	const AVCodecParameters *par = fmt->streams[vIdx]->codecpar;
	res.width = par->width;
	res.height = par->height;
	if (par->width <= 0 || par->height <= 0) {
		res.error = WallpaperValidationError::CorruptOrUnreadable;
		res.message = Spark::Tr(
			"Invalid media dimensions (0x0).",
			"Некорректные размеры медиа (0x0).",
			"Ungültige Medienabmessungen (0x0).");
		return res;
	}
	if (par->width > WallpaperEngine::kMaxAnimatedDimension
		|| par->height > WallpaperEngine::kMaxAnimatedDimension) {
		res.error = WallpaperValidationError::DimensionsExceeded;
		res.message = Spark::Tr(
			"Animated/video resolution %1x%2 exceeds safe limit (%3x%3).",
			"Разрешение анимации/видео %1x%2 превышает безопасный лимит (%3x%3).",
			"Auflösung %1x%2 überschreitet das sichere Limit (%3x%3).")
			.arg(par->width)
			.arg(par->height)
			.arg(WallpaperEngine::kMaxAnimatedDimension);
		return res;
	}

	auto dec = FFmpeg::MakeCodecPointer({ .stream = fmt->streams[vIdx] });
	auto frame = FFmpeg::MakeFramePointer();
	if (!dec || !frame) {
		res.error = WallpaperValidationError::UnsupportedFormat;
		res.message = Spark::Tr(
			"No compatible decoder available for this media codec.",
			"Нет совместимого декодера для этого кодека.",
			"Kein kompatibler Decoder für diesen Mediencodec verfügbar.");
		return res;
	}

	// Decode frame 0 to verify actual pixel conversion succeeds without error.
	FFmpeg::Packet pkt;
	bool decodedFirst = false;
	for (int attempts = 0; attempts < 64 && !decodedFirst; ++attempts) {
		const int r = av_read_frame(fmt.get(), &pkt.fields());
		if (r < 0) {
			break;
		}
		if (pkt.fields().stream_index == vIdx) {
			if (avcodec_send_packet(dec.get(), &pkt.fields()) >= 0) {
				if (avcodec_receive_frame(dec.get(), frame.get()) == 0
					&& frame->width > 0
					&& frame->height > 0) {
					QSize dstSize(frame->width, frame->height);
					const QSize fit(
						WallpaperEngine::kMaxRenderVideoWidth,
						WallpaperEngine::kMaxRenderVideoHeight);
					if (dstSize.width() > fit.width() || dstSize.height() > fit.height()) {
						dstSize.scale(fit, Qt::KeepAspectRatio);
					}
					dstSize.setWidth(std::max(2, dstSize.width() & ~1));
					dstSize.setHeight(std::max(2, dstSize.height() & ~1));
					auto sws = FFmpeg::MakeSwscalePointer(frame.get(), dstSize);
					auto slot = FFmpeg::CreateFrameStorage(dstSize);
					if (sws && !slot.isNull()) {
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
						decodedFirst = true;
						res.width = frame->width;
						res.height = frame->height;
					}
					av_frame_unref(frame.get());
				}
			}
		}
		av_packet_unref(&pkt.fields());
	}

	if (!decodedFirst) {
		// Flush once in case of single-frame GIF/WebP buffered inside decoder.
		avcodec_send_packet(dec.get(), nullptr);
		if (avcodec_receive_frame(dec.get(), frame.get()) == 0
			&& frame->width > 0
			&& frame->height > 0) {
			decodedFirst = true;
			res.width = frame->width;
			res.height = frame->height;
			av_frame_unref(frame.get());
		}
	}

	if (!decodedFirst) {
		res.error = WallpaperValidationError::CorruptOrUnreadable;
		res.message = Spark::Tr(
			"Failed to decode first frame of animated wallpaper (file may be damaged).",
			"Не удалось декодировать первый кадр анимации (возможно, файл повреждён).",
			"Erstes Frame des animierten Hintergrunds konnte nicht dekodiert werden.");
		return res;
	}

	res.ok = true;
	res.error = WallpaperValidationError::None;
	return res;
}

void OnAnimatedFrameReadyMain(uint64_t generation);

class AnimatedWallpaperPlayer final {
public:
	struct FrameSnapshot final {
		QImage image;
		uint64_t seq = 0;
		bool hasAlpha = false;
	};

	AnimatedWallpaperPlayer(
		QString path,
		uint64_t generation,
		bool startPaused)
	: _path(std::move(path))
	, _generation(generation)
	, _paused(startPaused) {
	}

	~AnimatedWallpaperPlayer() {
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
				OnAnimatedFrameReadyMain(gen);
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
		if (!vStream->codecpar
			|| vStream->codecpar->width <= 0
			|| vStream->codecpar->height <= 0
			|| vStream->codecpar->width > WallpaperEngine::kMaxAnimatedDimension
			|| vStream->codecpar->height > WallpaperEngine::kMaxAnimatedDimension) {
			return;
		}

		auto dec = FFmpeg::MakeCodecPointer({ .stream = vStream });
		if (!dec) {
			return;
		}

		const int rotation = FFmpeg::ReadRotationFromMetadata(vStream);
		const double tbSec = (vStream->time_base.num > 0 && vStream->time_base.den > 0)
			? av_q2d(vStream->time_base)
			: 0.0;

		double nativeFps = 20.0;
		if (vStream->avg_frame_rate.num > 0 && vStream->avg_frame_rate.den > 0) {
			nativeFps = av_q2d(vStream->avg_frame_rate);
		} else if (vStream->r_frame_rate.num > 0 && vStream->r_frame_rate.den > 0) {
			nativeFps = av_q2d(vStream->r_frame_rate);
		}
		if (!std::isfinite(nativeFps) || nativeFps < 1.0) {
			nativeFps = 15.0;
		}
		const double capFps = std::clamp(nativeFps, 1.0, 24.0);
		const double minPublishDeltaSec = (1.0 / capFps) - 0.002;
		const double fallbackStepSec = 1.0 / std::clamp(nativeFps, 1.0, 30.0);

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
					if (frame->width <= 0
						|| frame->height <= 0
						|| frame->width > WallpaperEngine::kMaxAnimatedDimension
						|| frame->height > WallpaperEngine::kMaxAnimatedDimension) {
						av_frame_unref(frame.get());
						continue;
					}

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

					if (publishedAnyEver
						&& lastPublishedRelSec >= 0.0
						&& (relSec - lastPublishedRelSec) < minPublishDeltaSec) {
						av_frame_unref(frame.get());
						continue;
					}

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
						? QSize(
							WallpaperEngine::kMaxRenderVideoHeight,
							WallpaperEngine::kMaxRenderVideoWidth)
						: QSize(
							WallpaperEngine::kMaxRenderVideoWidth,
							WallpaperEngine::kMaxRenderVideoHeight);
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

					const bool srcHasAlpha = (frame->format == AV_PIX_FMT_PAL8)
						|| (frame->format == AV_PIX_FMT_YUVA420P)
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
			avcodec_send_packet(dec.get(), nullptr);
			processDecodedFrames();

			if (_stopRequested.load(std::memory_order_acquire) || framesInLoop <= 0) {
				break;
			}
			if (framesInLoop == 1) {
				std::unique_lock lk(_wakeMutex);
				_wakeCv.wait(lk, [&] {
					return _stopRequested.load(std::memory_order_acquire);
				});
				break;
			}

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

struct EngineState final {
	std::mutex mutex;
	QSettings store;
	bool initialized = false;
	bool subscribed = false;

	bool wallpaperEnabled = false;
	QString wallpaperPath;
	int dimPercent = kDefaultDimPercent;
	int blurRadius = kDefaultBlurRadius;
	WallpaperFramingParams framing;
	WallpaperScope scope = WallpaperScope::WholeWindow;
	QStringList quarantine;
	QString startupRollbackNotice;
	bool sentinelArmed = false;

	std::atomic<bool> hasActiveWallpaperFlag{ false };
	std::atomic<bool> streamerModeFlag{ false };
	std::atomic<bool> anyWindowActiveAndVisibleFlag{ true };
	std::atomic<bool> shuttingDown{ false };

#if defined(SPARK_DESKTOP_BUILD)
	QString loadedMediaPath;
	QImage staticImage;
	uint64_t staticImageSeq = 0;
	bool isAnimated = false;
	uint64_t animatedGeneration = 0;
	std::unique_ptr<AnimatedWallpaperPlayer> player;

	QPixmap cachedPixmap;
	uint64_t cachedFrameSeq = 0;
	bool cachedIsAnimated = false;
	QSize cachedWinSize;
	int cachedDprMilli = 1000;
	int cachedBlur = -1;
	int cachedDim = -1;
	WallpaperFramingParams cachedFraming;

	QPointer<QObject> visibilityFilter;
	rpl::event_stream<> frameEvents;
	rpl::lifetime settingsLifetime;
#endif // SPARK_DESKTOP_BUILD

	EngineState()
	: store(SettingsFilePath(), QSettings::IniFormat) {
		store.beginGroup(QString::fromUtf8(kSettingsGroup));
	}

	~EngineState() {
#if defined(SPARK_DESKTOP_BUILD)
		shuttingDown.store(true, std::memory_order_release);
		if (player) {
			player->stop();
			player.reset();
		}
#endif // SPARK_DESKTOP_BUILD
	}
};

EngineState &State() {
	static EngineState instance;
	return instance;
}

#if defined(SPARK_DESKTOP_BUILD)

void ClearProcessedCacheLocked(EngineState &s) {
	s.cachedPixmap = QPixmap();
	s.cachedFrameSeq = 0;
	s.cachedWinSize = QSize();
	s.cachedBlur = -1;
	s.cachedDim = -1;
}

void UpdateActiveFlagLocked(EngineState &s) {
	const bool ready = s.isAnimated
		? (s.player && s.player->isValid())
		: !s.staticImage.isNull();
	s.hasActiveWallpaperFlag.store(
		s.wallpaperEnabled && ready,
		std::memory_order_release);
}

void SyncPlaybackLocked(EngineState &s) {
	const bool canPlay = s.wallpaperEnabled
		&& !s.shuttingDown.load(std::memory_order_acquire)
		&& !s.streamerModeFlag.load(std::memory_order_acquire)
		&& s.anyWindowActiveAndVisibleFlag.load(std::memory_order_acquire);
	if (s.player) {
		s.player->setPaused(!canPlay);
	}
}

void ArmSentinelLocked(EngineState &s, const QString &path) {
	s.sentinelArmed = true;
	s.store.setValue(QString::fromUtf8(kKeyLoadPending), true);
	s.store.setValue(QString::fromUtf8(kKeyPendingPath), path);
	s.store.sync();
}

void ScheduleSentinelClearMain() {
	if (!IsMainGuiThread()) {
		crl::on_main([] {
			ScheduleSentinelClearMain();
		});
		return;
	}
	QTimer::singleShot(kHealthyTickClearMs, [] {
		auto &s = State();
		std::lock_guard lock(s.mutex);
		if (s.sentinelArmed) {
			s.sentinelArmed = false;
			s.store.setValue(QString::fromUtf8(kKeyLoadPending), false);
			s.store.remove(QString::fromUtf8(kKeyPendingPath));
			s.store.sync();
		}
	});
}

void NotifyFramesChanged() {
	if (State().shuttingDown.load(std::memory_order_acquire)) {
		return;
	}
	if (!IsMainGuiThread()) {
		crl::on_main([] {
			NotifyFramesChanged();
		});
		return;
	}
	State().frameEvents.fire({});
	UpdateAllWindows();
}

void OnAnimatedFrameReadyMain(uint64_t generation) {
	auto &s = State();
	if (s.shuttingDown.load(std::memory_order_acquire)) {
		return;
	}
	bool shouldRepaint = false;
	bool shouldClearSentinel = false;
	{
		std::lock_guard lock(s.mutex);
		if (!s.isAnimated || !s.player || s.animatedGeneration != generation) {
			return;
		}
		s.player->clearUiNotifyQueued();
		UpdateActiveFlagLocked(s);
		if (s.sentinelArmed && s.player->isValid()) {
			shouldClearSentinel = true;
		}
		shouldRepaint = s.wallpaperEnabled
			&& !s.streamerModeFlag.load(std::memory_order_acquire)
			&& s.anyWindowActiveAndVisibleFlag.load(std::memory_order_acquire);
	}
	if (shouldClearSentinel) {
		ScheduleSentinelClearMain();
	}
	if (shouldRepaint) {
		State().frameEvents.fire({});
		UpdateAllWindows();
	}
}

[[nodiscard]] bool ComputeAnyWindowVisible(const QWidget *hidingWindow = nullptr) {
	if (!IsMainGuiThread()) {
		return true;
	}
	const auto appState = QGuiApplication::applicationState();
	if (appState == Qt::ApplicationSuspended || appState == Qt::ApplicationHidden) {
		return false;
	}
	const auto isWinVisible = [hidingWindow](const QWidget *w) {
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
			if (isWinVisible(window->widget())) {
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
		if (isWinVisible(w)) {
			return true;
		}
	}
	return false;
}

void RefreshVisibilityState(const QWidget *hidingWindow = nullptr) {
	auto &s = State();
	if (s.shuttingDown.load(std::memory_order_acquire) || !IsMainGuiThread()) {
		return;
	}
	const bool visible = ComputeAnyWindowVisible(hidingWindow);
	const bool previous = s.anyWindowActiveAndVisibleFlag.exchange(
		visible,
		std::memory_order_acq_rel);
	if (visible == previous) {
		return;
	}
	bool hadAnimated = false;
	{
		std::lock_guard lock(s.mutex);
		hadAnimated = s.isAnimated;
		SyncPlaybackLocked(s);
	}
	if (visible && hadAnimated) {
		NotifyFramesChanged();
	}
}

class WallpaperVisibilityFilter final : public QObject {
public:
	explicit WallpaperVisibilityFilter(QObject *parent = nullptr)
	: QObject(parent) {
	}

protected:
	bool eventFilter(QObject *watched, QEvent *event) override {
		if (!event) {
			return false;
		}
		switch (event->type()) {
		case QEvent::ApplicationStateChange:
			RefreshVisibilityState();
			break;
		case QEvent::WindowStateChange:
		case QEvent::Show:
			if (const auto *w = qobject_cast<const QWidget*>(watched)) {
				if (w->isWindow()) {
					RefreshVisibilityState();
				}
			}
			break;
		case QEvent::Hide:
			if (const auto *w = qobject_cast<const QWidget*>(watched)) {
				if (w->isWindow()) {
					RefreshVisibilityState(w);
				}
			}
			break;
		default:
			break;
		}
		return false;
	}
};

void ShutdownMediaMain() {
	auto &s = State();
	s.shuttingDown.store(true, std::memory_order_release);
	std::unique_ptr<AnimatedWallpaperPlayer> oldPlayer;
	{
		std::lock_guard lock(s.mutex);
		oldPlayer = std::move(s.player);
		++s.animatedGeneration;
		s.isAnimated = false;
		ClearProcessedCacheLocked(s);
		s.hasActiveWallpaperFlag.store(false, std::memory_order_release);
		if (s.sentinelArmed) {
			s.sentinelArmed = false;
			s.store.setValue(QString::fromUtf8(kKeyLoadPending), false);
			s.store.remove(QString::fromUtf8(kKeyPendingPath));
			s.store.sync();
		}
	}
	if (oldPlayer) {
		oldPlayer->stop();
		oldPlayer.reset();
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
		auto *filter = new WallpaperVisibilityFilter(app);
		app->installEventFilter(filter);
		s.visibilityFilter = filter;
		QObject::connect(app, &QCoreApplication::aboutToQuit, [] {
			ShutdownMediaMain();
		});
	}
	const bool visible = ComputeAnyWindowVisible();
	s.anyWindowActiveAndVisibleFlag.store(visible, std::memory_order_release);
	std::lock_guard lock(s.mutex);
	SyncPlaybackLocked(s);
}

void ShowStartupRollbackToastIfNeededMain() {
	const auto notice = WallpaperEngine::takeStartupRollbackNotice();
	if (notice.isEmpty()) {
		return;
	}
	QTimer::singleShot(1500, [notice] {
		if (!Core::IsAppLaunched()) {
			return;
		}
		if (const auto active = Core::App().activeWindow()) {
			active->showToast(notice);
		} else {
			::Ui::Toast::Show(notice);
		}
	});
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
	std::unique_ptr<AnimatedWallpaperPlayer> oldPlayerToStop;
	{
		std::lock_guard lock(s.mutex);
		enabled = s.wallpaperEnabled;
		targetPath = s.wallpaperPath;
		if (!enabled || targetPath.isEmpty()) {
			s.loadedMediaPath.clear();
			s.staticImage = QImage();
			s.isAnimated = false;
			++s.animatedGeneration;
			oldPlayerToStop = std::move(s.player);
			ClearProcessedCacheLocked(s);
			UpdateActiveFlagLocked(s);
		} else if (s.loadedMediaPath == targetPath
			&& ((s.isAnimated && s.player) || (!s.isAnimated && !s.staticImage.isNull()))) {
			SyncPlaybackLocked(s);
			UpdateActiveFlagLocked(s);
			return;
		}
	}

	if (oldPlayerToStop) {
		oldPlayerToStop->stop();
		oldPlayerToStop.reset();
	}
	if (!enabled || targetPath.isEmpty()) {
		return;
	}

	// Re-validate candidate before loading so externally mutated/corrupted files
	// cannot crash or OOM the process at boot.
	const auto check = WallpaperEngine::validateCandidate(targetPath, true);
	if (!check.ok) {
		{
			std::lock_guard lock(s.mutex);
			s.wallpaperEnabled = false;
			s.store.setValue(QString::fromUtf8(kKeyWallpaperEnabled), false);
			s.store.sync();
			UpdateActiveFlagLocked(s);
		}
		NotifyFramesChanged();
		return;
	}

	{
		std::lock_guard lock(s.mutex);
		ArmSentinelLocked(s, targetPath);
	}

	if (check.isAnimatedOrVideo) {
		std::unique_ptr<AnimatedWallpaperPlayer> prevPlayer;
		{
			std::lock_guard lock(s.mutex);
			if (s.wallpaperPath != targetPath || !s.wallpaperEnabled) {
				return;
			}
			ClearProcessedCacheLocked(s);
			s.staticImage = QImage();
			s.isAnimated = true;
			s.loadedMediaPath = targetPath;
			prevPlayer = std::move(s.player);
			const auto gen = ++s.animatedGeneration;
			const bool startPaused = !s.wallpaperEnabled
				|| s.streamerModeFlag.load(std::memory_order_acquire)
				|| !s.anyWindowActiveAndVisibleFlag.load(std::memory_order_acquire);
			s.player = std::make_unique<AnimatedWallpaperPlayer>(
				targetPath,
				gen,
				startPaused);
			s.player->start();
			UpdateActiveFlagLocked(s);
		}
		if (prevPlayer) {
			prevPlayer->stop();
			prevPlayer.reset();
		}
		return;
	}

	// Static image path: bounded allocation limit + downscale BEFORE full decode.
	QImageReader::setAllocationLimit(kStaticAllocLimitMb);
	QImageReader reader(targetPath);
	reader.setAutoTransform(true);
	const QSize rawSize = reader.size();
	if (rawSize.isValid()
		&& (rawSize.width() > WallpaperEngine::kMaxStaticLoadWidth
			|| rawSize.height() > WallpaperEngine::kMaxStaticLoadHeight)) {
		QSize target = rawSize;
		target.scale(
			WallpaperEngine::kMaxStaticLoadWidth,
			WallpaperEngine::kMaxStaticLoadHeight,
			Qt::KeepAspectRatio);
		reader.setScaledSize(target);
	}
	QImage loadedStatic = reader.read();

	std::unique_ptr<AnimatedWallpaperPlayer> prevPlayer;
	{
		std::lock_guard lock(s.mutex);
		if (s.wallpaperPath != targetPath || !s.wallpaperEnabled) {
			return;
		}
		ClearProcessedCacheLocked(s);
		prevPlayer = std::move(s.player);
		++s.animatedGeneration;
		s.isAnimated = false;
		s.loadedMediaPath = targetPath;
		s.staticImage = std::move(loadedStatic);
		++s.staticImageSeq;
		UpdateActiveFlagLocked(s);
	}
	if (prevPlayer) {
		prevPlayer->stop();
		prevPlayer.reset();
	}
	ScheduleSentinelClearMain();
	NotifyFramesChanged();
}

#endif // SPARK_DESKTOP_BUILD

} // namespace

void WallpaperEngine::ensureInitialized() {
	auto &s = State();
	bool shouldSubscribe = false;
	bool shouldLoadMedia = false;
	bool hadCrashRollback = false;
	{
		std::lock_guard lock(s.mutex);
		if (s.initialized) {
			return;
		}
		s.initialized = true;

		s.quarantine = s.store.value(QString::fromUtf8(kKeyQuarantine)).toStringList();
		s.wallpaperEnabled = s.store.value(
			QString::fromUtf8(kKeyWallpaperEnabled),
			false).toBool();
		s.wallpaperPath = s.store.value(
			QString::fromUtf8(kKeyWallpaperPath)).toString();
		s.dimPercent = std::clamp(
			s.store.value(QString::fromUtf8(kKeyWallpaperDim), kDefaultDimPercent).toInt(),
			kMinDimPercent,
			kMaxDimPercent);
		s.blurRadius = std::clamp(
			s.store.value(QString::fromUtf8(kKeyWallpaperBlur), kDefaultBlurRadius).toInt(),
			kMinBlurRadius,
			kMaxBlurRadius);
		s.framing.fitMode = ClampFitMode(
			s.store.value(
				QString::fromUtf8(kKeyWallpaperFitMode),
				static_cast<int>(WallpaperFitMode::AdaptiveSharp)).toInt());
		s.framing.aspect = ClampAspectPreset(
			s.store.value(
				QString::fromUtf8(kKeyWallpaperAspect),
				static_cast<int>(WallpaperAspectPreset::Auto)).toInt());
		s.scope = ClampScope(
			s.store.value(
				QString::fromUtf8(kKeyWallpaperScope),
				static_cast<int>(WallpaperScope::WholeWindow)).toInt());
		s.framing.zoomPercent = std::clamp(
			s.store.value(QString::fromUtf8(kKeyWallpaperZoom), kDefaultZoomPercent).toInt(),
			kMinZoomPercent,
			kMaxZoomPercent);
		s.framing.offsetXPercent = std::clamp(
			s.store.value(QString::fromUtf8(kKeyWallpaperOffsetX), 0).toInt(),
			kMinOffsetPercent,
			kMaxOffsetPercent);
		s.framing.offsetYPercent = std::clamp(
			s.store.value(QString::fromUtf8(kKeyWallpaperOffsetY), 0).toInt(),
			kMinOffsetPercent,
			kMaxOffsetPercent);
		s.framing.ambientMargins = s.store.value(
			QString::fromUtf8(kKeyWallpaperAmbientMargins),
			true).toBool();

		// Two-phase startup crash-sentinel check: if previous launch died while
		// loading a wallpaper, disable it automatically and quarantine the file.
		const bool wasPending = s.store.value(
			QString::fromUtf8(kKeyLoadPending),
			false).toBool();
		const QString pendingPath = s.store.value(
			QString::fromUtf8(kKeyPendingPath)).toString();
		if (wasPending) {
			const QString offending = !pendingPath.isEmpty()
				? pendingPath
				: s.wallpaperPath;
			if (!offending.isEmpty()) {
				const QString fp = FileFingerprint(offending);
				if (!s.quarantine.contains(fp)) {
					s.quarantine.push_back(fp);
					if (s.quarantine.size() > 32) {
						s.quarantine.removeFirst();
					}
					s.store.setValue(QString::fromUtf8(kKeyQuarantine), s.quarantine);
				}
			}
			s.wallpaperEnabled = false;
			s.store.setValue(QString::fromUtf8(kKeyWallpaperEnabled), false);
			s.store.setValue(QString::fromUtf8(kKeyLoadPending), false);
			s.store.remove(QString::fromUtf8(kKeyPendingPath));
			s.store.sync();
			s.startupRollbackNotice = Spark::Tr(
				"Your previous wallpaper caused a startup crash, so Spark disabled it automatically.",
				"Предыдущие обои вызвали сбой при запуске — Spark автоматически отключил их.",
				"Der vorherige Hintergrund hat einen Absturz verursacht und wurde automatisch deaktiviert.");
			hadCrashRollback = true;
		}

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
		auto subscribe = [hadCrashRollback] {
			InstallVisibilityFilterOnceMain();
			auto &st = State();
			SparkSettings::changes(
			) | rpl::filter([](const QString &key) {
				return (key == QStringLiteral("streamerMode"))
					|| (key == QStringLiteral("Power.BackupImported"));
			}) | rpl::on_next([](const QString &key) {
				auto &inner = State();
				if (key == QStringLiteral("streamerMode")) {
					const bool streamer = SparkSettings::streamerMode();
					inner.streamerModeFlag.store(streamer, std::memory_order_release);
					{
						std::lock_guard lock(inner.mutex);
						SyncPlaybackLocked(inner);
					}
					NotifyFramesChanged();
				} else if (key == QStringLiteral("Power.BackupImported")) {
					WallpaperEngine::reloadFromStore();
				}
			}, st.settingsLifetime);
			if (hadCrashRollback) {
				ShowStartupRollbackToastIfNeededMain();
			}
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
#else
	Q_UNUSED(shouldSubscribe);
	Q_UNUSED(shouldLoadMedia);
	Q_UNUSED(hadCrashRollback);
#endif // SPARK_DESKTOP_BUILD
}

bool WallpaperEngine::isAnimatedOrVideoPath(const QString &path) {
	return LooksLikeAnimatedFormat(path);
}

bool WallpaperEngine::isQuarantinedPath(const QString &path) {
	ensureInitialized();
	if (path.isEmpty()) {
		return false;
	}
	const QString fp = FileFingerprint(path);
	auto &s = State();
	std::lock_guard lock(s.mutex);
	return s.quarantine.contains(fp);
}

void WallpaperEngine::clearQuarantine() {
	ensureInitialized();
	auto &s = State();
	std::lock_guard lock(s.mutex);
	s.quarantine.clear();
	s.store.remove(QString::fromUtf8(kKeyQuarantine));
	s.store.sync();
}

QString WallpaperEngine::takeStartupRollbackNotice() {
	auto &s = State();
	std::lock_guard lock(s.mutex);
	QString out = s.startupRollbackNotice;
	s.startupRollbackNotice.clear();
	return out;
}

WallpaperValidationResult WallpaperEngine::validateCandidate(
		const QString &path,
		bool allowQuarantined) {
	WallpaperValidationResult res;
	const QString trimmed = path.trimmed();
	const QFileInfo fi(trimmed);
	if (trimmed.isEmpty() || !fi.exists() || !fi.isFile()) {
		res.error = WallpaperValidationError::MissingFile;
		res.message = Spark::Tr(
			"Selected wallpaper file does not exist.",
			"Выбранный файл обоев не найден.",
			"Die ausgewählte Hintergrunddatei existiert nicht.");
		return res;
	}
	res.fileBytes = fi.size();
	if (res.fileBytes <= 0) {
		res.error = WallpaperValidationError::CorruptOrUnreadable;
		res.message = Spark::Tr(
			"Selected wallpaper file is empty.",
			"Выбранный файл обоев пуст.",
			"Die ausgewählte Hintergrunddatei ist leer.");
		return res;
	}
	if (!allowQuarantined && isQuarantinedPath(trimmed)) {
		res.error = WallpaperValidationError::Quarantined;
		res.message = Spark::Tr(
			"This file previously crashed Spark and is quarantined. Choose another file or clear quarantine.",
			"Этот файл ранее вызвал сбой Spark и помещён в карантин. Выберите другой файл.",
			"Diese Datei hat zuvor einen Absturz verursacht und steht unter Quarantäne.");
		return res;
	}

	const bool isVideoExt = HasVideoExtension(trimmed);
	const bool isAnimated = LooksLikeAnimatedFormat(trimmed);
	res.isAnimatedOrVideo = isAnimated;

	if (isVideoExt) {
		if (res.fileBytes > kMaxVideoBytes) {
			res.error = WallpaperValidationError::TooLarge;
			res.message = Spark::Tr(
				"Video wallpaper exceeds the 200 MB safety limit.",
				"Видео-обои превышают безопасный лимит 200 МБ.",
				"Video-Hintergrund überschreitet das Limit von 200 MB.");
			return res;
		}
#if defined(SPARK_DESKTOP_BUILD)
		return ProbeAnimatedWithFfmpeg(trimmed, res.fileBytes);
#else
		res.ok = true;
		return res;
#endif
	}

	if (isAnimated) {
		if (res.fileBytes > kMaxAnimatedImageBytes) {
			res.error = WallpaperValidationError::TooLarge;
			res.message = Spark::Tr(
				"Animated GIF/WebP exceeds the 50 MB safety limit.",
				"Анимация GIF/WebP превышает безопасный лимит 50 МБ.",
				"Animiertes GIF/WebP überschreitet das Limit von 50 MB.");
			return res;
		}
#if defined(SPARK_DESKTOP_BUILD)
		return ProbeAnimatedWithFfmpeg(trimmed, res.fileBytes);
#else
		res.ok = true;
		return res;
#endif
	}

	// Static image validation.
	if (res.fileBytes > kMaxStaticImageBytes) {
		res.error = WallpaperValidationError::TooLarge;
		res.message = Spark::Tr(
			"Image wallpaper exceeds the 25 MB safety limit.",
			"Изображение обоев превышает безопасный лимит 25 МБ.",
			"Bild-Hintergrund überschreitet das Limit von 25 MB.");
		return res;
	}

	QImageReader::setAllocationLimit(kStaticAllocLimitMb);
	QImageReader reader(trimmed);
	reader.setAutoTransform(true);
	if (!reader.canRead()) {
		res.error = WallpaperValidationError::UnsupportedFormat;
		res.message = Spark::Tr(
			"Unsupported or damaged image file.",
			"Неподдерживаемый или повреждённый файл изображения.",
			"Nicht unterstützte oder beschädigte Bilddatei.");
		return res;
	}
	const QSize sz = reader.size();
	if (!sz.isValid() || sz.width() <= 0 || sz.height() <= 0) {
		res.error = WallpaperValidationError::CorruptOrUnreadable;
		res.message = Spark::Tr(
			"Could not read image dimensions (file may be corrupted).",
			"Не удалось прочитать размеры изображения (файл повреждён).",
			"Bildabmessungen konnten nicht gelesen werden.");
		return res;
	}
	res.width = sz.width();
	res.height = sz.height();
	if (sz.width() > kMaxStaticDimension || sz.height() > kMaxStaticDimension) {
		res.error = WallpaperValidationError::DimensionsExceeded;
		res.message = Spark::Tr(
			"Image resolution %1x%2 exceeds safe limit (%3x%3).",
			"Разрешение изображения %1x%2 превышает безопасный лимит (%3x%3).",
			"Bildauflösung %1x%2 überschreitet das Limit (%3x%3).")
			.arg(sz.width())
			.arg(sz.height())
			.arg(kMaxStaticDimension);
		return res;
	}

	res.ok = true;
	res.error = WallpaperValidationError::None;
	return res;
}

bool WallpaperEngine::enabled() {
	ensureInitialized();
	auto &s = State();
	std::lock_guard lock(s.mutex);
	return s.wallpaperEnabled;
}

bool WallpaperEngine::setEnabled(bool value, QString *outError) {
	ensureInitialized();
	if (value) {
		const QString curPath = path();
		if (!curPath.isEmpty()) {
			const auto check = validateCandidate(curPath, false);
			if (!check.ok) {
				if (outError) {
					*outError = check.message;
				}
				return false;
			}
		}
	}
	{
		auto &s = State();
		std::lock_guard lock(s.mutex);
		if (s.wallpaperEnabled == value) {
			return true;
		}
		s.wallpaperEnabled = value;
		s.store.setValue(QString::fromUtf8(kKeyWallpaperEnabled), value);
		s.store.sync();
	}
#if defined(SPARK_DESKTOP_BUILD)
	ReloadWallpaperMediaMain();
	NotifyFramesChanged();
#endif
	return true;
}

QString WallpaperEngine::path() {
	ensureInitialized();
	auto &s = State();
	std::lock_guard lock(s.mutex);
	return s.wallpaperPath;
}

bool WallpaperEngine::setPathValidated(
		const QString &candidatePath,
		bool alsoEnable,
		QString *outError,
		bool allowQuarantined) {
	ensureInitialized();
	const QString trimmed = candidatePath.trimmed();
	if (trimmed.isEmpty()) {
		clearWallpaper();
		return true;
	}
	const auto check = validateCandidate(trimmed, allowQuarantined);
	if (!check.ok) {
		if (outError) {
			*outError = check.message;
		}
		return false;
	}
	{
		auto &s = State();
		std::lock_guard lock(s.mutex);
		s.wallpaperPath = trimmed;
		s.store.setValue(QString::fromUtf8(kKeyWallpaperPath), trimmed);
		if (alsoEnable) {
			s.wallpaperEnabled = true;
			s.store.setValue(QString::fromUtf8(kKeyWallpaperEnabled), true);
		}
		s.store.sync();
	}
#if defined(SPARK_DESKTOP_BUILD)
	ReloadWallpaperMediaMain();
	NotifyFramesChanged();
#endif
	return true;
}

void WallpaperEngine::clearWallpaper() {
	ensureInitialized();
	{
		auto &s = State();
		std::lock_guard lock(s.mutex);
		s.wallpaperEnabled = false;
		s.wallpaperPath.clear();
		s.store.setValue(QString::fromUtf8(kKeyWallpaperEnabled), false);
		s.store.remove(QString::fromUtf8(kKeyWallpaperPath));
		s.store.sync();
	}
#if defined(SPARK_DESKTOP_BUILD)
	ReloadWallpaperMediaMain();
	NotifyFramesChanged();
#endif
}

int WallpaperEngine::dimPercent() {
	ensureInitialized();
	auto &s = State();
	std::lock_guard lock(s.mutex);
	return s.dimPercent;
}

void WallpaperEngine::setDimPercent(int percent) {
	ensureInitialized();
	const int clamped = std::clamp(percent, kMinDimPercent, kMaxDimPercent);
	{
		auto &s = State();
		std::lock_guard lock(s.mutex);
		if (s.dimPercent == clamped) {
			return;
		}
		s.dimPercent = clamped;
		s.store.setValue(QString::fromUtf8(kKeyWallpaperDim), clamped);
		s.store.sync();
	}
#if defined(SPARK_DESKTOP_BUILD)
	NotifyFramesChanged();
#endif
}

int WallpaperEngine::blurRadius() {
	ensureInitialized();
	auto &s = State();
	std::lock_guard lock(s.mutex);
	return s.blurRadius;
}

void WallpaperEngine::setBlurRadius(int radius) {
	ensureInitialized();
	const int clamped = std::clamp(radius, kMinBlurRadius, kMaxBlurRadius);
	{
		auto &s = State();
		std::lock_guard lock(s.mutex);
		if (s.blurRadius == clamped) {
			return;
		}
		s.blurRadius = clamped;
		s.store.setValue(QString::fromUtf8(kKeyWallpaperBlur), clamped);
		s.store.sync();
	}
#if defined(SPARK_DESKTOP_BUILD)
	NotifyFramesChanged();
#endif
}

WallpaperFitMode WallpaperEngine::fitMode() {
	ensureInitialized();
	auto &s = State();
	std::lock_guard lock(s.mutex);
	return s.framing.fitMode;
}

void WallpaperEngine::setFitMode(WallpaperFitMode mode) {
	ensureInitialized();
	const auto clamped = ClampFitMode(static_cast<int>(mode));
	{
		auto &s = State();
		std::lock_guard lock(s.mutex);
		if (s.framing.fitMode == clamped) {
			return;
		}
		s.framing.fitMode = clamped;
		s.store.setValue(QString::fromUtf8(kKeyWallpaperFitMode), static_cast<int>(clamped));
		s.store.sync();
#if defined(SPARK_DESKTOP_BUILD)
		ClearProcessedCacheLocked(s);
#endif
	}
#if defined(SPARK_DESKTOP_BUILD)
	NotifyFramesChanged();
#endif
}

WallpaperAspectPreset WallpaperEngine::aspectPreset() {
	ensureInitialized();
	auto &s = State();
	std::lock_guard lock(s.mutex);
	return s.framing.aspect;
}

void WallpaperEngine::setAspectPreset(WallpaperAspectPreset preset) {
	ensureInitialized();
	const auto clamped = ClampAspectPreset(static_cast<int>(preset));
	{
		auto &s = State();
		std::lock_guard lock(s.mutex);
		if (s.framing.aspect == clamped) {
			return;
		}
		s.framing.aspect = clamped;
		s.store.setValue(QString::fromUtf8(kKeyWallpaperAspect), static_cast<int>(clamped));
		s.store.sync();
#if defined(SPARK_DESKTOP_BUILD)
		ClearProcessedCacheLocked(s);
#endif
	}
#if defined(SPARK_DESKTOP_BUILD)
	NotifyFramesChanged();
#endif
}

WallpaperScope WallpaperEngine::scope() {
	ensureInitialized();
	auto &s = State();
	std::lock_guard lock(s.mutex);
	return s.scope;
}

void WallpaperEngine::setScope(WallpaperScope value) {
	ensureInitialized();
	const auto clamped = ClampScope(static_cast<int>(value));
	{
		auto &s = State();
		std::lock_guard lock(s.mutex);
		if (s.scope == clamped) {
			return;
		}
		s.scope = clamped;
		s.store.setValue(QString::fromUtf8(kKeyWallpaperScope), static_cast<int>(clamped));
		s.store.sync();
#if defined(SPARK_DESKTOP_BUILD)
		ClearProcessedCacheLocked(s);
#endif
	}
#if defined(SPARK_DESKTOP_BUILD)
	NotifyFramesChanged();
#endif
}

int WallpaperEngine::zoomPercent() {
	ensureInitialized();
	auto &s = State();
	std::lock_guard lock(s.mutex);
	return s.framing.zoomPercent;
}

void WallpaperEngine::setZoomPercent(int percent) {
	ensureInitialized();
	const int clamped = std::clamp(percent, kMinZoomPercent, kMaxZoomPercent);
	{
		auto &s = State();
		std::lock_guard lock(s.mutex);
		if (s.framing.zoomPercent == clamped) {
			return;
		}
		s.framing.zoomPercent = clamped;
		s.store.setValue(QString::fromUtf8(kKeyWallpaperZoom), clamped);
		s.store.sync();
#if defined(SPARK_DESKTOP_BUILD)
		ClearProcessedCacheLocked(s);
#endif
	}
#if defined(SPARK_DESKTOP_BUILD)
	NotifyFramesChanged();
#endif
}

int WallpaperEngine::offsetXPercent() {
	ensureInitialized();
	auto &s = State();
	std::lock_guard lock(s.mutex);
	return s.framing.offsetXPercent;
}

void WallpaperEngine::setOffsetXPercent(int percent) {
	ensureInitialized();
	const int clamped = std::clamp(percent, kMinOffsetPercent, kMaxOffsetPercent);
	{
		auto &s = State();
		std::lock_guard lock(s.mutex);
		if (s.framing.offsetXPercent == clamped) {
			return;
		}
		s.framing.offsetXPercent = clamped;
		s.store.setValue(QString::fromUtf8(kKeyWallpaperOffsetX), clamped);
		s.store.sync();
#if defined(SPARK_DESKTOP_BUILD)
		ClearProcessedCacheLocked(s);
#endif
	}
#if defined(SPARK_DESKTOP_BUILD)
	NotifyFramesChanged();
#endif
}

int WallpaperEngine::offsetYPercent() {
	ensureInitialized();
	auto &s = State();
	std::lock_guard lock(s.mutex);
	return s.framing.offsetYPercent;
}

void WallpaperEngine::setOffsetYPercent(int percent) {
	ensureInitialized();
	const int clamped = std::clamp(percent, kMinOffsetPercent, kMaxOffsetPercent);
	{
		auto &s = State();
		std::lock_guard lock(s.mutex);
		if (s.framing.offsetYPercent == clamped) {
			return;
		}
		s.framing.offsetYPercent = clamped;
		s.store.setValue(QString::fromUtf8(kKeyWallpaperOffsetY), clamped);
		s.store.sync();
#if defined(SPARK_DESKTOP_BUILD)
		ClearProcessedCacheLocked(s);
#endif
	}
#if defined(SPARK_DESKTOP_BUILD)
	NotifyFramesChanged();
#endif
}

bool WallpaperEngine::ambientMargins() {
	ensureInitialized();
	auto &s = State();
	std::lock_guard lock(s.mutex);
	return s.framing.ambientMargins;
}

void WallpaperEngine::setAmbientMargins(bool value) {
	ensureInitialized();
	{
		auto &s = State();
		std::lock_guard lock(s.mutex);
		if (s.framing.ambientMargins == value) {
			return;
		}
		s.framing.ambientMargins = value;
		s.store.setValue(QString::fromUtf8(kKeyWallpaperAmbientMargins), value);
		s.store.sync();
#if defined(SPARK_DESKTOP_BUILD)
		ClearProcessedCacheLocked(s);
#endif
	}
#if defined(SPARK_DESKTOP_BUILD)
	NotifyFramesChanged();
#endif
}

void WallpaperEngine::resetFraming() {
	ensureInitialized();
	{
		auto &s = State();
		std::lock_guard lock(s.mutex);
		s.framing = WallpaperFramingParams{};
		s.scope = WallpaperScope::WholeWindow;
		s.store.setValue(QString::fromUtf8(kKeyWallpaperFitMode), static_cast<int>(s.framing.fitMode));
		s.store.setValue(QString::fromUtf8(kKeyWallpaperAspect), static_cast<int>(s.framing.aspect));
		s.store.setValue(QString::fromUtf8(kKeyWallpaperScope), static_cast<int>(s.scope));
		s.store.setValue(QString::fromUtf8(kKeyWallpaperZoom), s.framing.zoomPercent);
		s.store.setValue(QString::fromUtf8(kKeyWallpaperOffsetX), 0);
		s.store.setValue(QString::fromUtf8(kKeyWallpaperOffsetY), 0);
		s.store.setValue(QString::fromUtf8(kKeyWallpaperAmbientMargins), true);
		s.store.sync();
#if defined(SPARK_DESKTOP_BUILD)
		ClearProcessedCacheLocked(s);
#endif
	}
#if defined(SPARK_DESKTOP_BUILD)
	NotifyFramesChanged();
#endif
}

QSize WallpaperEngine::sourceResolution() {
	const auto img = currentSourceImage();
	return img.isNull() ? QSize() : img.size();
}

bool WallpaperEngine::hasActiveWallpaper() noexcept {
	const auto &s = State();
	return s.hasActiveWallpaperFlag.load(std::memory_order_acquire)
		&& !s.streamerModeFlag.load(std::memory_order_acquire);
}

bool WallpaperEngine::hasLoadedFrame() {
	ensureInitialized();
	auto &s = State();
	std::lock_guard lock(s.mutex);
	if (!s.wallpaperEnabled) {
		return false;
	}
#if defined(SPARK_DESKTOP_BUILD)
	if (s.isAnimated) {
		return s.player && s.player->isValid();
	}
	return !s.staticImage.isNull();
#else
	return false;
#endif
}

QImage WallpaperEngine::currentSourceImage() {
	ensureInitialized();
	auto &s = State();
	std::lock_guard lock(s.mutex);
#if defined(SPARK_DESKTOP_BUILD)
	if (s.isAnimated && s.player && s.player->isValid()) {
		return s.player->snapshotFrame().image;
	}
	if (!s.staticImage.isNull()) {
		return s.staticImage;
	}
#endif
	return QImage();
}

QPixmap WallpaperEngine::acquireWindowPixmap(
		const QSize &logicalWinSize,
		qreal dpr) {
#if !defined(SPARK_DESKTOP_BUILD)
	Q_UNUSED(logicalWinSize);
	Q_UNUSED(dpr);
	return QPixmap();
#else
	auto &s = State();
	const int dprMilli = std::max(1000, int(std::lround(dpr * 1000.0)));

	bool isAnimated = false;
	int blur = 0;
	int dim = 0;
	WallpaperFramingParams framing;
	uint64_t animGen = 0;
	uint64_t frameSeq = 0;
	bool hasAlpha = true;
	QImage sourceImage;

	{
		std::lock_guard lock(s.mutex);
		if (!s.wallpaperEnabled || logicalWinSize.isEmpty()) {
			return QPixmap();
		}
		blur = s.blurRadius;
		dim = s.dimPercent;
		framing = s.framing;
		isAnimated = s.isAnimated;

		if (isAnimated) {
			if (!s.player || !s.player->isValid()) {
				return QPixmap();
			}
			animGen = s.animatedGeneration;
			const auto snap = s.player->snapshotFrame();
			if (snap.image.isNull()) {
				return QPixmap();
			}
			frameSeq = snap.seq;
			hasAlpha = snap.hasAlpha;
			if (!s.cachedPixmap.isNull()
				&& s.cachedIsAnimated
				&& s.cachedFrameSeq == frameSeq
				&& s.cachedWinSize == logicalWinSize
				&& s.cachedDprMilli == dprMilli
				&& s.cachedBlur == blur
				&& s.cachedDim == dim
				&& s.cachedFraming == framing) {
				return s.cachedPixmap;
			}
			sourceImage = snap.image;
		} else {
			if (s.staticImage.isNull()) {
				return QPixmap();
			}
			frameSeq = s.staticImageSeq;
			hasAlpha = s.staticImage.hasAlphaChannel();
			if (!s.cachedPixmap.isNull()
				&& !s.cachedIsAnimated
				&& s.cachedFrameSeq == frameSeq
				&& s.cachedWinSize == logicalWinSize
				&& s.cachedDprMilli == dprMilli
				&& s.cachedBlur == blur
				&& s.cachedDim == dim
				&& s.cachedFraming == framing) {
				return s.cachedPixmap;
			}
			sourceImage = s.staticImage;
		}
	}

	QPixmap processed = BuildProcessedPixmap(
		sourceImage,
		logicalWinSize,
		dpr,
		blur,
		dim,
		framing,
		!hasAlpha,
		isAnimated);
	if (processed.isNull()) {
		return QPixmap();
	}

	{
		std::lock_guard lock(s.mutex);
		if (s.wallpaperEnabled
			&& s.isAnimated == isAnimated
			&& (!isAnimated || s.animatedGeneration == animGen)) {
			s.cachedPixmap = processed;
			s.cachedFrameSeq = frameSeq;
			s.cachedIsAnimated = isAnimated;
			s.cachedWinSize = logicalWinSize;
			s.cachedDprMilli = dprMilli;
			s.cachedBlur = blur;
			s.cachedDim = dim;
			s.cachedFraming = framing;
		}
	}
	return processed;
#endif
}

QPixmap WallpaperEngine::renderPreviewPixmap(
		const QSize &logicalPreviewSize,
		qreal dpr) {
#if !defined(SPARK_DESKTOP_BUILD)
	Q_UNUSED(logicalPreviewSize);
	Q_UNUSED(dpr);
	return QPixmap();
#else
	if (logicalPreviewSize.isEmpty()) {
		return QPixmap();
	}
	auto &s = State();
	int blur = 0;
	int dim = 0;
	WallpaperFramingParams framing;
	bool isAnimated = false;
	bool hasAlpha = true;
	QImage sourceImage;
	{
		std::lock_guard lock(s.mutex);
		if (!s.wallpaperEnabled) {
			return QPixmap();
		}
		blur = s.blurRadius;
		dim = s.dimPercent;
		framing = s.framing;
		isAnimated = s.isAnimated;
		if (isAnimated) {
			if (!s.player || !s.player->isValid()) {
				return QPixmap();
			}
			const auto snap = s.player->snapshotFrame();
			sourceImage = snap.image;
			hasAlpha = snap.hasAlpha;
		} else {
			sourceImage = s.staticImage;
			hasAlpha = s.staticImage.hasAlphaChannel();
		}
	}
	if (sourceImage.isNull()) {
		return QPixmap();
	}
	// Scale blur proportionally to the preview height so blur looks faithful to full window.
	const int previewBlur = (blur > 0)
		? std::max(1, int(std::lround(blur * std::min(1.0, logicalPreviewSize.height() / 720.0))))
		: 0;
	// In NativePixel mode, scale preview proportionally against a reference 1280px desktop width
	// so the preview accurately shows how big the native wallpaper will appear on screen.
	QImage effectiveSource = sourceImage;
	if (framing.fitMode == WallpaperFitMode::NativePixel) {
		const double ratio = std::clamp(logicalPreviewSize.width() / 1280.0, 0.15, 1.0);
		const QSize scaledNative(
			std::max(1, int(std::lround(sourceImage.width() * ratio * std::max(dpr, 1.0)))),
			std::max(1, int(std::lround(sourceImage.height() * ratio * std::max(dpr, 1.0)))));
		effectiveSource = sourceImage.scaled(
			scaledNative,
			Qt::IgnoreAspectRatio,
			Qt::SmoothTransformation);
	}
	return BuildProcessedPixmap(
		effectiveSource,
		logicalPreviewSize,
		dpr,
		previewBlur,
		dim,
		framing,
		!hasAlpha,
		false);
#endif
}

void WallpaperEngine::reloadFromStore() {
	{
		auto &s = State();
		std::lock_guard lock(s.mutex);
		s.store.sync();
		s.initialized = false;
	}
	ensureInitialized();
#if defined(SPARK_DESKTOP_BUILD)
	ReloadWallpaperMediaMain();
	NotifyFramesChanged();
#endif
}

void WallpaperEngine::armExternalWallpaperSentinel(const QString &path) {
	ensureInitialized();
	auto &s = State();
	std::lock_guard lock(s.mutex);
	ArmSentinelLocked(s, path);
}

void WallpaperEngine::disarmExternalWallpaperSentinel() {
#if defined(SPARK_DESKTOP_BUILD)
	ScheduleSentinelClearMain();
#endif
}

rpl::producer<> WallpaperEngine::framesChanged() {
	ensureInitialized();
#if defined(SPARK_DESKTOP_BUILD)
	return State().frameEvents.events();
#else
	return rpl::never<>();
#endif
}

} // namespace Spark
