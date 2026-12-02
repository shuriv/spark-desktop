// Whole-app and per-chat wallpaper engine with off-thread FFmpeg decoding.
#pragma once

#include <QtCore/QSize>
#include <QtCore/QString>
#include <QtGui/QImage>
#include <QtGui/QPixmap>

#include <rpl/producer.h>

#include <cstdint>

namespace Spark {

enum class WallpaperValidationError : int {
	None = 0,
	MissingFile = 1,
	TooLarge = 2,
	DimensionsExceeded = 3,
	UnsupportedFormat = 4,
	CorruptOrUnreadable = 5,
	Quarantined = 6,
};

enum class WallpaperFitMode : int {
	Cover = 0,
	Contain = 1,
	AdaptiveSharp = 2,
	NativePixel = 3,
	Stretch = 4,
};

enum class WallpaperAspectPreset : int {
	Auto = 0,
	Ratio16x9 = 1,
	Ratio16x10 = 2,
	Ratio4x3 = 3,
	Ratio1x1 = 4,
	Ratio9x16 = 5,
};

enum class WallpaperScope : int {
	WholeWindow = 0,
	ChatOnly = 1,
};

struct WallpaperValidationResult final {
	bool ok = false;
	bool isAnimatedOrVideo = false;
	WallpaperValidationError error = WallpaperValidationError::None;
	int width = 0;
	int height = 0;
	qint64 fileBytes = 0;
	QString message;
};

class WallpaperEngine final {
public:
	static constexpr qint64 kMaxStaticImageBytes = qint64(25) * 1024 * 1024;
	static constexpr qint64 kMaxAnimatedImageBytes = qint64(50) * 1024 * 1024;
	static constexpr qint64 kMaxVideoBytes = qint64(200) * 1024 * 1024;
	static constexpr int kMaxStaticDimension = 8192;
	static constexpr int kMaxStaticLoadWidth = 3840;
	static constexpr int kMaxStaticLoadHeight = 2160;
	static constexpr int kMaxAnimatedDimension = 4096;
	static constexpr int kMaxRenderVideoWidth = 2560;
	static constexpr int kMaxRenderVideoHeight = 1440;

	static void ensureInitialized();

	[[nodiscard]] static WallpaperValidationResult validateCandidate(
		const QString &path,
		bool allowQuarantined = false);

	[[nodiscard]] static bool isAnimatedOrVideoPath(const QString &path);
	[[nodiscard]] static bool isQuarantinedPath(const QString &path);
	static void clearQuarantine();

	[[nodiscard]] static QString takeStartupRollbackNotice();

	[[nodiscard]] static bool enabled();
	static bool setEnabled(bool value, QString *outError = nullptr);

	[[nodiscard]] static QString path();
	static bool setPathValidated(
		const QString &candidatePath,
		bool alsoEnable,
		QString *outError = nullptr,
		bool allowQuarantined = false);
	static void clearWallpaper();

	[[nodiscard]] static int dimPercent();
	static void setDimPercent(int percent);

	[[nodiscard]] static int blurRadius();
	static void setBlurRadius(int radius);

	[[nodiscard]] static WallpaperFitMode fitMode();
	static void setFitMode(WallpaperFitMode mode);

	[[nodiscard]] static WallpaperAspectPreset aspectPreset();
	static void setAspectPreset(WallpaperAspectPreset preset);

	[[nodiscard]] static WallpaperScope scope();
	static void setScope(WallpaperScope value);

	[[nodiscard]] static int zoomPercent(); // 50..200
	static void setZoomPercent(int percent);

	[[nodiscard]] static int offsetXPercent(); // -100..100
	static void setOffsetXPercent(int percent);

	[[nodiscard]] static int offsetYPercent(); // -100..100
	static void setOffsetYPercent(int percent);

	[[nodiscard]] static bool ambientMargins();
	static void setAmbientMargins(bool value);

	static void resetFraming();

	[[nodiscard]] static bool hasActiveWallpaper() noexcept;
	[[nodiscard]] static bool hasLoadedFrame();
	[[nodiscard]] static QSize sourceResolution();
	[[nodiscard]] static QImage currentSourceImage();
	[[nodiscard]] static QPixmap acquireWindowPixmap(
		const QSize &logicalWinSize,
		qreal dpr);
	[[nodiscard]] static QPixmap renderPreviewPixmap(
		const QSize &logicalPreviewSize,
		qreal dpr);

	static void reloadFromStore();

	static void armExternalWallpaperSentinel(const QString &path);
	static void disarmExternalWallpaperSentinel();

	[[nodiscard]] static rpl::producer<> framesChanged();
};

} // namespace Spark
