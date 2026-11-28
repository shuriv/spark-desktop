// Spark Desktop - Crash-safe whole-app & per-chat wallpaper engine.
// Unifies animated GIF/WebP/APNG/MP4/WebM/MKV decoding on off-thread FFmpeg,
// enforces pre-decode file/dimension caps, and guards startup against boot-loops.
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
	static constexpr int kMaxRenderVideoWidth = 1920;
	static constexpr int kMaxRenderVideoHeight = 1080;

	static void ensureInitialized();

	// Pre-validates file size, header dimensions, and frame-0 decodability
	// BEFORE committing any wallpaper path to persistent settings.
	[[nodiscard]] static WallpaperValidationResult validateCandidate(
		const QString &path,
		bool allowQuarantined = false);

	[[nodiscard]] static bool isAnimatedOrVideoPath(const QString &path);
	[[nodiscard]] static bool isQuarantinedPath(const QString &path);
	static void clearQuarantine();

	// Startup rollback notice (non-empty once if previous boot crashed during load).
	[[nodiscard]] static QString takeStartupRollbackNotice();

	// Whole-app wallpaper state & parameters.
	[[nodiscard]] static bool enabled();
	static bool setEnabled(bool value, QString *outError = nullptr);

	[[nodiscard]] static QString path();
	// Validates candidate before persisting. Returns false on rejection without mutating state.
	static bool setPathValidated(
		const QString &candidatePath,
		bool alsoEnable,
		QString *outError = nullptr,
		bool allowQuarantined = false);
	static void clearWallpaper();

	[[nodiscard]] static int dimPercent(); // 0..90
	static void setDimPercent(int percent);

	[[nodiscard]] static int blurRadius(); // 0..30
	static void setBlurRadius(int radius);

	// Fast lock-free readiness check for hot paintEvent paths.
	[[nodiscard]] static bool hasActiveWallpaper() noexcept;
	[[nodiscard]] static bool hasLoadedFrame();
	[[nodiscard]] static QImage currentSourceImage();
	[[nodiscard]] static QPixmap acquireWindowPixmap(
		const QSize &logicalWinSize,
		qreal dpr);

	// Called by backup import / streamer mode hooks to reload state safely.
	static void reloadFromStore();

	// Per-chat wallpaper startup sentinel guard helpers.
	static void armExternalWallpaperSentinel(const QString &path);
	static void disarmExternalWallpaperSentinel();

	[[nodiscard]] static rpl::producer<> framesChanged();
};

} // namespace Spark
