// Spark Desktop - Process-lifetime resumable HTTPS asset installer with
// streaming SHA-256 verification, disk-space checks, and multi-file bundle support.
#pragma once

#include <QtCore/QByteArray>
#include <QtCore/QString>
#include <QtCore/QVector>

#include <rpl/producer.h>

#include <cstdint>
#include <functional>
#include <optional>

namespace Spark {

enum class AssetTransferStatus : int {
	Idle = 0,
	Queued = 1,
	Downloading = 2,
	Verifying = 3,
	Completed = 4,
	Cancelled = 5,
	Failed = 6,
};

struct AssetFileSpec final {
	QString url;
	QString targetPath;
	QString expectedSha256; // Optional for user-supplied custom URLs; required for catalog items.
	qint64 expectedBytes = 0;
	std::function<bool(const QByteArray &header, QString *outError)> magicValidator;
};

struct AssetInstallRequest final {
	QString id;
	QString displayName;
	QVector<AssetFileSpec> files;
	qint64 reserveFreeBytes = qint64(256) * 1024 * 1024;
};

struct AssetTransferState final {
	QString id;
	QString displayName;
	AssetTransferStatus status = AssetTransferStatus::Idle;
	int currentFileIndex = 0;
	int totalFiles = 0;
	qint64 bytesReceived = 0;
	qint64 bytesTotal = 0;
	QString errorMessage;
};

class AssetInstaller final {
public:
	static AssetInstaller &instance();

	// Security validation helpers (exposed for unit tests and pre-flight UI checks).
	[[nodiscard]] static bool isSafeDownloadUrl(
		const QString &url,
		QString *outError = nullptr);
	[[nodiscard]] static QString sanitizeFileName(const QString &rawName);
	[[nodiscard]] static bool validateGgufMagic(
		const QByteArray &header,
		QString *outError = nullptr);
	[[nodiscard]] static bool validateFontMagic(
		const QByteArray &header,
		QString *outError = nullptr);
	[[nodiscard]] static bool validateOnnxOrJsonMagic(
		const QString &fileName,
		const QByteArray &header,
		QString *outError = nullptr);
	[[nodiscard]] static qint64 availableDiskBytes(const QString &dirPath);

	// Enqueues a download bundle. Returns false immediately if validation fails
	// (invalid URL, insufficient disk space, or already active).
	bool enqueue(AssetInstallRequest request, QString *outImmediateError = nullptr);
	void cancel(const QString &id);
	void cancelAll();

	[[nodiscard]] std::optional<AssetTransferState> state(const QString &id) const;
	[[nodiscard]] bool isActive(const QString &id) const;
	[[nodiscard]] rpl::producer<AssetTransferState> stateChanges();

private:
	AssetInstaller();
	~AssetInstaller();
	AssetInstaller(const AssetInstaller &) = delete;
	AssetInstaller &operator=(const AssetInstaller &) = delete;

	struct Impl;
	Impl *_impl = nullptr;
};

} // namespace Spark
