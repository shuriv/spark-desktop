// Spark Desktop - Global Font Manager implementation.
#include "spark/fonts/spark_font_manager.h"

#include "spark/core/spark_asset_installer.h"
#include "spark/features/spark_media_radar.h"
#include "spark/spark_i18n.h"
#include "spark/spark_settings.h"

#include <QtCore/QDir>
#include <QtCore/QDirIterator>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QSettings>
#include <QtGui/QFont>
#include <QtGui/QFontDatabase>
#include <QtGui/QFontInfo>

#include <rpl/event_stream.h>

#include <algorithm>
#include <atomic>
#include <mutex>
#include <set>

#if defined(SPARK_DESKTOP_BUILD)
#include "core/application.h"
#include "core/core_settings.h"
#endif // SPARK_DESKTOP_BUILD

namespace Spark {
namespace {

constexpr auto kSettingsGroup = "SparkDesktop";
constexpr auto kKeyUiFont = "Fonts.UiFamily";
constexpr auto kKeyMonoFont = "Fonts.MonoFamily";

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

struct FontState final {
	std::mutex mutex;
	QSettings store;
	bool initialized = false;
	bool earlyRegistered = false;
	bool restartPending = false;
	QString uiFamily;
	QString monoFamily;
	std::set<QString> registeredPaths;
	rpl::event_stream<> changes;

	FontState()
	: store(SettingsFilePath(), QSettings::IniFormat) {
		store.beginGroup(QString::fromUtf8(kSettingsGroup));
	}
};

FontState &State() {
	static FontState inst;
	return inst;
}

void EnsureLoadedLocked(FontState &s) {
	if (s.initialized) {
		return;
	}
	s.initialized = true;
	s.uiFamily = s.store.value(QString::fromUtf8(kKeyUiFont)).toString().trimmed();
	s.monoFamily = s.store.value(QString::fromUtf8(kKeyMonoFont)).toString().trimmed();
	if (s.monoFamily.isEmpty()) {
		// Migrate legacy monospace setting from Batch 3 if present.
		const auto legacyMono = MediaRadar::customMonoFontFamily().trimmed();
		if (!legacyMono.isEmpty()) {
			s.monoFamily = legacyMono;
		}
	}
}

[[nodiscard]] bool ValidateFontFileOnDisk(
		const QString &filePath,
		QString *outError) {
	const QFileInfo fi(filePath);
	if (!fi.exists() || !fi.isFile()) {
		if (outError) {
			*outError = Spark::Tr(
				"Font file does not exist.",
				"Файл шрифта не найден.",
				"Schriftartdatei existiert nicht.");
		}
		return false;
	}
	if (fi.size() <= 0 || fi.size() > FontManager::kMaxFontFileBytes) {
		if (outError) {
			*outError = Spark::Tr(
				"Font file size exceeds the 16 MB safety limit.",
				"Размер файла шрифта превышает безопасный лимит 16 МБ.",
				"Schriftartdatei überschreitet das Limit von 16 MB.");
		}
		return false;
	}
	QFile f(filePath);
	if (!f.open(QIODevice::ReadOnly)) {
		if (outError) {
			*outError = Spark::Tr(
				"Cannot read font file.",
				"Не удалось прочитать файл шрифта.",
				"Schriftartdatei kann nicht gelesen werden.");
		}
		return false;
	}
	const QByteArray header = f.read(16);
	return AssetInstaller::validateFontMagic(header, outError);
}

[[nodiscard]] QString RegisterSingleFileLocked(
		FontState &s,
		const QString &filePath,
		QString *outError) {
	const QString abs = QFileInfo(filePath).absoluteFilePath();
	if (!ValidateFontFileOnDisk(abs, outError)) {
		return QString();
	}
	if (s.registeredPaths.count(abs)) {
		const int id = QFontDatabase::addApplicationFont(abs);
		if (id >= 0) {
			const auto fams = QFontDatabase::applicationFontFamilies(id);
			return fams.isEmpty() ? QString() : fams.front();
		}
		return QString();
	}
	const int id = QFontDatabase::addApplicationFont(abs);
	if (id < 0) {
		if (outError) {
			*outError = Spark::Tr(
				"Qt failed to load font file (file may be damaged or unsupported by Windows GDI).",
				"Не удалось загрузить шрифт (файл повреждён или не поддерживается Windows GDI).",
				"Schriftart konnte nicht geladen werden (beschädigt oder von GDI nicht unterstützt).");
		}
		return QString();
	}
	s.registeredPaths.insert(abs);
	const auto fams = QFontDatabase::applicationFontFamilies(id);
	return fams.isEmpty() ? QString() : fams.front();
}

} // namespace

QString FontManager::fontsRootDir() {
	const QString dir = SparkSettings::appDataDir() + QStringLiteral("/fonts");
	QDir().mkpath(dir);
	return dir;
}

QString FontManager::catalogFontsDir() {
	const QString dir = fontsRootDir() + QStringLiteral("/catalog");
	QDir().mkpath(dir);
	return dir;
}

QString FontManager::localFontsDir() {
	const QString dir = fontsRootDir() + QStringLiteral("/local");
	QDir().mkpath(dir);
	return dir;
}

void FontManager::registerInstalledFontsEarly() {
	auto &s = State();
	std::lock_guard lock(s.mutex);
	EnsureLoadedLocked(s);
	if (s.earlyRegistered) {
		return;
	}
	s.earlyRegistered = true;

	const QString root = SparkSettings::appDataDir() + QStringLiteral("/fonts");
	if (!QDir(root).exists()) {
		return;
	}
	QDirIterator it(
		root,
		QStringList{ QStringLiteral("*.ttf"), QStringLiteral("*.otf") },
		QDir::Files,
		QDirIterator::Subdirectories);
	while (it.hasNext()) {
		const QString path = it.next();
		[[maybe_unused]] const auto registered = RegisterSingleFileLocked(s, path, nullptr);
	}
}

QString FontManager::uiFontFamily() {
	auto &s = State();
	std::lock_guard lock(s.mutex);
	EnsureLoadedLocked(s);
	if (!s.uiFamily.isEmpty()) {
		// Verify family still exists (e.g. if user deleted font files externally).
		if (QFontDatabase::families().contains(s.uiFamily, Qt::CaseInsensitive)) {
			return s.uiFamily;
		}
		return QString(); // Safe fallback to default Open Sans without erasing user key.
	}
#if defined(SPARK_DESKTOP_BUILD)
	if (Core::IsAppLaunched()) {
		return Core::App().settings().customFontFamily().trimmed();
	}
#endif
	return QString();
}

void FontManager::setUiFontFamily(const QString &family) {
	const QString clean = family.trimmed();
	bool changed = false;
	{
		auto &s = State();
		std::lock_guard lock(s.mutex);
		EnsureLoadedLocked(s);
		if (s.uiFamily != clean) {
			s.uiFamily = clean;
			if (clean.isEmpty()) {
				s.store.remove(QString::fromUtf8(kKeyUiFont));
			} else {
				s.store.setValue(QString::fromUtf8(kKeyUiFont), clean);
			}
			s.store.sync();
			s.restartPending = true;
			changed = true;
		}
	}
#if defined(SPARK_DESKTOP_BUILD)
	if (Core::IsAppLaunched()) {
		Core::App().settings().setCustomFontFamily(clean);
		Core::App().saveSettingsDelayed();
	}
#endif
	if (changed) {
		State().changes.fire({});
	}
}

QString FontManager::monoFontFamily() {
	auto &s = State();
	std::lock_guard lock(s.mutex);
	EnsureLoadedLocked(s);
	if (!s.monoFamily.isEmpty()
		&& QFontDatabase::families().contains(s.monoFamily, Qt::CaseInsensitive)) {
		return s.monoFamily;
	}
	return QString();
}

void FontManager::setMonoFontFamily(const QString &family) {
	const QString clean = family.trimmed();
	bool changed = false;
	{
		auto &s = State();
		std::lock_guard lock(s.mutex);
		EnsureLoadedLocked(s);
		if (s.monoFamily != clean) {
			s.monoFamily = clean;
			if (clean.isEmpty()) {
				s.store.remove(QString::fromUtf8(kKeyMonoFont));
			} else {
				s.store.setValue(QString::fromUtf8(kKeyMonoFont), clean);
			}
			s.store.sync();
			s.restartPending = true;
			changed = true;
		}
	}
	MediaRadar::setCustomMonoFontFamily(clean);
	if (changed) {
		State().changes.fire({});
	}
}

void FontManager::resetToDefaults() {
	setUiFontFamily(QString());
	setMonoFontFamily(QString());
}

bool FontManager::restartPending() {
	auto &s = State();
	std::lock_guard lock(s.mutex);
	return s.restartPending;
}

bool FontManager::supportsCyrillic(const QString &family) {
	if (family.trimmed().isEmpty()) {
		return false;
	}
	const auto systems = QFontDatabase::writingSystems(family);
	return systems.contains(QFontDatabase::Cyrillic);
}

QStringList FontManager::listSystemFamilies(
		bool cyrillicOnly,
		bool monospaceOnly) {
	const auto all = QFontDatabase::families();
	QStringList out;
	out.reserve(all.size());
	for (const auto &fam : all) {
		if (fam.startsWith(QLatin1Char('@')) || fam.trimmed().isEmpty()) {
			continue;
		}
		if (cyrillicOnly && !supportsCyrillic(fam)) {
			continue;
		}
		if (monospaceOnly && !QFontDatabase::isFixedPitch(fam)) {
			continue;
		}
		out.push_back(fam);
	}
	std::sort(out.begin(), out.end(), [](const QString &a, const QString &b) {
		return a.compare(b, Qt::CaseInsensitive) < 0;
	});
	return out;
}

QString FontManager::importLocalFontFile(
		const QString &sourcePath,
		QString *outError) {
	if (!ValidateFontFileOnDisk(sourcePath, outError)) {
		return QString();
	}
	const QString safeName = AssetInstaller::sanitizeFileName(QFileInfo(sourcePath).fileName());
	const QString destPath = localFontsDir() + QLatin1Char('/') + safeName;
	if (QFileInfo(sourcePath).absoluteFilePath() != QFileInfo(destPath).absoluteFilePath()) {
		if (QFile::exists(destPath)) {
			QFile::remove(destPath);
		}
		if (!QFile::copy(sourcePath, destPath)) {
			if (outError) {
				*outError = Spark::Tr(
					"Failed to copy font into Spark fonts folder.",
					"Не удалось скопировать шрифт в папку шрифтов Spark.",
					"Schriftart konnte nicht in den Spark-Schriftartenordner kopiert werden.");
			}
			return QString();
		}
	}

	auto &s = State();
	QString family;
	{
		std::lock_guard lock(s.mutex);
		family = RegisterSingleFileLocked(s, destPath, outError);
	}
	if (family.isEmpty()) {
		QFile::remove(destPath);
		return QString();
	}
	s.changes.fire({});
	return family;
}

QString FontManager::registerFontDirectory(
		const QString &dirPath,
		QString *outError) {
	QString primaryFamily;
	auto &s = State();
	{
		std::lock_guard lock(s.mutex);
		QDirIterator it(
			dirPath,
			QStringList{ QStringLiteral("*.ttf"), QStringLiteral("*.otf") },
			QDir::Files);
		while (it.hasNext()) {
			const QString fam = RegisterSingleFileLocked(s, it.next(), outError);
			if (!fam.isEmpty() && primaryFamily.isEmpty()) {
				primaryFamily = fam;
			}
		}
	}
	if (!primaryFamily.isEmpty()) {
		s.changes.fire({});
	}
	return primaryFamily;
}

rpl::producer<> FontManager::fontSettingsChanged() {
	return State().changes.events();
}

} // namespace Spark
