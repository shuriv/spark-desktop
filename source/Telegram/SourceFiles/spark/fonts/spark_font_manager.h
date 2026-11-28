// Spark Desktop - Global Font Manager (early QFontDatabase registration,
// Cyrillic system font filtering, local .ttf/.otf import, and UI/Mono persistence).
#pragma once

#include <QtCore/QString>
#include <QtCore/QStringList>

#include <rpl/producer.h>

namespace Spark {

class FontManager final {
public:
	static constexpr qint64 kMaxFontFileBytes = qint64(16) * 1024 * 1024;

	// Must run at startup BEFORE style::SetCustomFont() and style::internal::StartFonts().
	static void registerInstalledFontsEarly();

	[[nodiscard]] static QString fontsRootDir();
	[[nodiscard]] static QString catalogFontsDir();
	[[nodiscard]] static QString localFontsDir();

	// Global UI font (synced with Telegram Core::Settings::customFontFamily).
	[[nodiscard]] static QString uiFontFamily();
	static void setUiFontFamily(const QString &family);

	// Global monospace font (for code blocks and developer tools).
	[[nodiscard]] static QString monoFontFamily();
	static void setMonoFontFamily(const QString &family);

	static void resetToDefaults();

	// Whether the user changed UI or monospace font during this session and a restart
	// is recommended to rebuild cached lib_ui FontData* tables.
	[[nodiscard]] static bool restartPending();

	// System & registered font discovery.
	[[nodiscard]] static QStringList listSystemFamilies(
		bool cyrillicOnly = true,
		bool monospaceOnly = false);
	[[nodiscard]] static bool supportsCyrillic(const QString &family);

	// Validates a raw static .ttf/.otf file (<= 16 MB, valid SFNT/OTTO magic)
	// and copies it into <appDataDir>/fonts/local/, registering it immediately.
	// Returns the primary registered Qt family name on success, or empty on failure.
	[[nodiscard]] static QString importLocalFontFile(
		const QString &sourcePath,
		QString *outError = nullptr);

	// Registers a directory of freshly downloaded .ttf/.otf files immediately so
	// live preview inside Font Manager can render them without restart.
	[[nodiscard]] static QString registerFontDirectory(
		const QString &dirPath,
		QString *outError = nullptr);

	[[nodiscard]] static rpl::producer<> fontSettingsChanged();
};

} // namespace Spark
