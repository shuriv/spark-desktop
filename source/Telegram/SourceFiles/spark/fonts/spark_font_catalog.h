// Spark Desktop - Curated static Cyrillic font catalog (Windows GDI-safe,
// commit-pinned URLs + SHA-256 digests, installed on demand via AssetInstaller).
#pragma once

#include <QtCore/QString>
#include <QtCore/QVector>

#include <cstdint>

namespace Spark {

enum class FontRoleKind : int {
	Ui = 0,
	Monospace = 1,
};

struct FontFileEntry final {
	QString fileName;
	QString url;
	qint64 bytes = 0;
	QString sha256;
};

struct FontCatalogEntry final {
	QString id;
	QString displayName;
	QString qtFamilyName;
	FontRoleKind role = FontRoleKind::Ui;
	QString license;
	QString descriptionEn;
	QString descriptionRu;
	QString descriptionDe;
	QVector<FontFileEntry> files;

	[[nodiscard]] qint64 totalBytes() const;
};

class FontCatalog final {
public:
	[[nodiscard]] static const QVector<FontCatalogEntry> &entries();
	[[nodiscard]] static const FontCatalogEntry *findById(const QString &id);

	[[nodiscard]] static QString installDirFor(const FontCatalogEntry &entry);
	[[nodiscard]] static bool isInstalled(const FontCatalogEntry &entry);
	[[nodiscard]] static QString transferIdFor(const QString &entryId);

	// Enqueues an on-demand download of all static weight TTF files in the family.
	static bool enqueueInstall(
		const FontCatalogEntry &entry,
		QString *outError = nullptr);

	// Deletes a downloaded catalog font family from <appDataDir>/fonts/catalog/<id>/.
	static bool removeInstalled(
		const FontCatalogEntry &entry,
		QString *outError = nullptr);
};

} // namespace Spark
