// Spark Desktop - Process-lifetime resumable HTTPS asset installer.
#include "spark/core/spark_asset_installer.h"

#include "spark/spark_i18n.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QCryptographicHash>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QPointer>
#include <QtCore/QRegularExpression>
#include <QtCore/QStorageInfo>
#include <QtCore/QUrl>
#include <QtNetwork/QHostAddress>
#include <QtNetwork/QNetworkAccessManager>
#include <QtNetwork/QNetworkReply>
#include <QtNetwork/QNetworkRequest>

#include <rpl/event_stream.h>

#include <algorithm>
#include <deque>
#include <map>
#include <memory>
#include <mutex>

namespace Spark {
namespace {

[[nodiscard]] bool IsBlockedHost(const QString &rawHost) {
	const auto host = rawHost.trimmed().toLower();
	if (host.isEmpty()) {
		return true;
	}
	if (host == QStringLiteral("localhost")
		|| host.endsWith(QStringLiteral(".localhost"))
		|| host.endsWith(QStringLiteral(".local"))
		|| host.endsWith(QStringLiteral(".internal"))
		|| host == QStringLiteral("metadata.google.internal")) {
		return true;
	}
	QString bare = host;
	if (bare.startsWith(QLatin1Char('[')) && bare.endsWith(QLatin1Char(']'))) {
		bare = bare.mid(1, bare.size() - 2);
	}
	QHostAddress addr;
	if (addr.setAddress(bare)) {
		if (addr.isLoopback()
			|| addr.isLinkLocal()
			|| addr.isMulticast()
			|| addr.isNull()
			|| addr.isBroadcast()) {
			return true;
		}
		bool okV4 = false;
		const quint32 ipv4 = addr.toIPv4Address(&okV4);
		if (okV4) {
			const quint8 a = static_cast<quint8>((ipv4 >> 24) & 0xFFu);
			const quint8 b = static_cast<quint8>((ipv4 >> 16) & 0xFFu);
			// Block 0.0.0.0/8, 10.0.0.0/8, 100.64.0.0/10, 127.0.0.0/8,
			// 169.254.0.0/16, 172.16.0.0/12, 192.168.0.0/16.
			if (a == 0 || a == 10 || a == 127) {
				return true;
			}
			if (a == 100 && (b >= 64 && b <= 127)) {
				return true;
			}
			if (a == 169 && b == 254) {
				return true;
			}
			if (a == 172 && (b >= 16 && b <= 31)) {
				return true;
			}
			if (a == 192 && b == 168) {
				return true;
			}
		} else {
			// Block IPv6 unique local fc00::/7.
			const auto bytes = addr.toIPv6Address();
			if ((bytes.c[0] & 0xFEu) == 0xFCu) {
				return true;
			}
		}
	}
	return false;
}

[[nodiscard]] QString ComputeFileSha256Hex(const QString &path, QByteArray *outHeader) {
	QFile f(path);
	if (!f.open(QIODevice::ReadOnly)) {
		return QString();
	}
	QCryptographicHash hasher(QCryptographicHash::Sha256);
	bool capturedHeader = false;
	while (!f.atEnd()) {
		const QByteArray chunk = f.read(1024 * 1024);
		if (chunk.isEmpty()) {
			break;
		}
		if (!capturedHeader && outHeader) {
			*outHeader = chunk.left(64);
			capturedHeader = true;
		}
		hasher.addData(chunk);
	}
	return QString::fromLatin1(hasher.result().toHex()).toLower();
}

} // namespace

bool AssetInstaller::isSafeDownloadUrl(const QString &urlStr, QString *outError) {
	const QUrl url(urlStr.trimmed());
	if (!url.isValid() || url.isRelative()) {
		if (outError) {
			*outError = Spark::Tr(
				"Invalid URL format.",
				"Некорректный формат URL.",
				"Ungültiges URL-Format.");
		}
		return false;
	}
	if (url.scheme().compare(QStringLiteral("https"), Qt::CaseInsensitive) != 0) {
		if (outError) {
			*outError = Spark::Tr(
				"Only HTTPS download URLs are permitted.",
				"Разрешены только HTTPS-ссылки для загрузки.",
				"Es sind nur HTTPS-Download-URLs zulässig.");
		}
		return false;
	}
	if (IsBlockedHost(url.host())) {
		if (outError) {
			*outError = Spark::Tr(
				"Local or private network URLs are blocked for security.",
				"Локальные и приватные сетевые адреса заблокированы.",
				"Lokale oder private Netzwerkadressen sind gesperrt.");
		}
		return false;
	}
	return true;
}

QString AssetInstaller::sanitizeFileName(const QString &rawName) {
	QString base = QFileInfo(rawName.trimmed()).fileName();
	static const QRegularExpression kUnsafe(QStringLiteral(R"([^A-Za-z0-9._-])"));
	base.replace(kUnsafe, QStringLiteral("_"));
	while (base.startsWith(QLatin1Char('.'))) {
		base.remove(0, 1);
	}
	if (base.isEmpty() || base == QStringLiteral(".") || base == QStringLiteral("..")) {
		return QStringLiteral("downloaded_asset.bin");
	}
	return base;
}

bool AssetInstaller::validateGgufMagic(const QByteArray &header, QString *outError) {
	if (header.size() >= 4 && header.startsWith("GGUF")) {
		return true;
	}
	if (outError) {
		*outError = Spark::Tr(
			"File is not a valid GGUF model (missing GGUF magic header).",
			"Файл не является корректной моделью GGUF (неверный заголовок).",
			"Datei ist kein gültiges GGUF-Modell (GGUF-Header fehlt).");
	}
	return false;
}

bool AssetInstaller::validateFontMagic(const QByteArray &header, QString *outError) {
	if (header.size() >= 4) {
		const unsigned char b0 = static_cast<unsigned char>(header[0]);
		const unsigned char b1 = static_cast<unsigned char>(header[1]);
		const unsigned char b2 = static_cast<unsigned char>(header[2]);
		const unsigned char b3 = static_cast<unsigned char>(header[3]);
		// TrueType (00 01 00 00), OpenType CFF (OTTO), TrueType Collection (ttcf), Apple TrueType (true).
		const bool isTtf = (b0 == 0x00 && b1 == 0x01 && b2 == 0x00 && b3 == 0x00);
		const bool isOtf = (header.startsWith("OTTO"));
		const bool isTtc = (header.startsWith("ttcf"));
		const bool isTrue = (header.startsWith("true"));
		if (isTtf || isOtf || isTtc || isTrue) {
			return true;
		}
	}
	if (outError) {
		*outError = Spark::Tr(
			"File is not a valid TTF/OTF font file.",
			"Файл не является корректным шрифтом TTF/OTF.",
			"Datei ist keine gültige TTF/OTF-Schriftartdatei.");
	}
	return false;
}

bool AssetInstaller::validateOnnxOrJsonMagic(
		const QString &fileName,
		const QByteArray &header,
		QString *outError) {
	if (fileName.endsWith(QStringLiteral(".json"), Qt::CaseInsensitive)) {
		const auto trimmed = header.trimmed();
		if (!trimmed.isEmpty() && (trimmed.startsWith('{') || trimmed.startsWith('['))) {
			return true;
		}
		if (outError) {
			*outError = Spark::Tr(
				"Tokenizer file is not valid JSON.",
				"Файл токенизатора не является корректным JSON.",
				"Tokenizer-Datei ist kein gültiges JSON.");
		}
		return false;
	}
	// ONNX protobuf files never begin with HTML/XML error pages.
	const auto lower = header.trimmed().toLower();
	if (header.size() >= 16
		&& !lower.startsWith("<!doctype")
		&& !lower.startsWith("<html")
		&& !lower.startsWith("<?xml")) {
		return true;
	}
	if (outError) {
		*outError = Spark::Tr(
			"Downloaded ONNX file appears corrupted or invalid.",
			"Загруженный файл ONNX повреждён или некорректен.",
			"Heruntergeladene ONNX-Datei ist beschädigt oder ungültig.");
	}
	return false;
}

qint64 AssetInstaller::availableDiskBytes(const QString &dirPath) {
	QDir().mkpath(dirPath);
	const QStorageInfo storage(dirPath);
	return storage.isValid() ? storage.bytesAvailable() : -1;
}

struct AssetInstaller::Impl final {
	struct ActiveJob final {
		AssetInstallRequest request;
		AssetTransferState state;
		int fileIndex = 0;
		qint64 completedFilesBytes = 0;
		qint64 resumeOffset = 0;
		QVector<QString> stagedPartPaths;
		QPointer<QNetworkReply> reply;
		std::shared_ptr<QFile> partFile;
		bool cancelRequested = false;
	};

	QNetworkAccessManager network;
	mutable std::mutex mutex;
	std::map<QString, AssetTransferState> states;
	std::deque<std::shared_ptr<ActiveJob>> queue;
	std::shared_ptr<ActiveJob> current;
	rpl::event_stream<AssetTransferState> changes;

	void publishState(const AssetTransferState &st) {
		{
			std::lock_guard lock(mutex);
			states[st.id] = st;
		}
		changes.fire_copy(st);
	}

	void cleanupJobParts(const std::shared_ptr<ActiveJob> &job, bool deleteParts) {
		if (!job) {
			return;
		}
		if (job->partFile) {
			job->partFile->flush();
			job->partFile->close();
			job->partFile.reset();
		}
		if (deleteParts) {
			for (const auto &p : job->stagedPartPaths) {
				QFile::remove(p);
			}
			for (const auto &spec : job->request.files) {
				QFile::remove(spec.targetPath + QStringLiteral(".part"));
			}
		}
	}

	void finishJob(
			const std::shared_ptr<ActiveJob> &job,
			AssetTransferStatus status,
			const QString &errorMsg,
			bool deleteParts) {
		cleanupJobParts(job, deleteParts);
		job->state.status = status;
		job->state.errorMessage = errorMsg;
		publishState(job->state);
		if (current == job) {
			current.reset();
		}
		pumpNext();
	}

	void commitAllFilesAndFinish(const std::shared_ptr<ActiveJob> &job) {
		job->state.status = AssetTransferStatus::Verifying;
		publishState(job->state);

		// Verify all files before committing any file atomically.
		for (int i = 0; i < job->request.files.size(); ++i) {
			const auto &spec = job->request.files[i];
			const QString partPath = spec.targetPath + QStringLiteral(".part");
			const QFileInfo fi(partPath);
			if (!fi.exists() || fi.size() <= 0) {
				finishJob(
					job,
					AssetTransferStatus::Failed,
					Spark::Tr(
						"Downloaded file is empty or missing.",
						"Загруженный файл пуст или отсутствует.",
						"Heruntergeladene Datei ist leer oder fehlt."),
					true);
				return;
			}
			QByteArray header;
			const QString actualSha = ComputeFileSha256Hex(partPath, &header);
			if (!spec.expectedSha256.trimmed().isEmpty()) {
				const QString expected = spec.expectedSha256.trimmed().toLower();
				if (actualSha != expected) {
					finishJob(
						job,
						AssetTransferStatus::Failed,
						Spark::Tr(
							"SHA-256 integrity check failed for %1.",
							"Проверка целостности SHA-256 не пройдена для %1.",
							"SHA-256-Integritätsprüfung fehlgeschlagen für %1.")
							.arg(QFileInfo(spec.targetPath).fileName()),
						true);
					return;
				}
			}
			if (spec.magicValidator) {
				QString magicErr;
				if (!spec.magicValidator(header, &magicErr)) {
					finishJob(
						job,
						AssetTransferStatus::Failed,
						magicErr.isEmpty()
							? Spark::Tr(
								"Downloaded file format validation failed.",
								"Проверка формата загруженного файла не пройдена.",
								"Formatprüfung der heruntergeladenen Datei fehlgeschlagen.")
							: magicErr,
						true);
					return;
				}
			}
		}

		// Commit all verified .part files to their final targets.
		for (const auto &spec : job->request.files) {
			const QString partPath = spec.targetPath + QStringLiteral(".part");
			QDir().mkpath(QFileInfo(spec.targetPath).absolutePath());
			if (QFile::exists(spec.targetPath)) {
				QFile::remove(spec.targetPath);
			}
			if (!QFile::rename(partPath, spec.targetPath)) {
				finishJob(
					job,
					AssetTransferStatus::Failed,
					Spark::Tr(
						"Failed to save file to %1.",
						"Не удалось сохранить файл в %1.",
						"Datei konnte nicht unter %1 gespeichert werden.")
						.arg(QFileInfo(spec.targetPath).fileName()),
					true);
				return;
			}
		}

		job->state.bytesReceived = std::max(job->state.bytesReceived, job->state.bytesTotal);
		finishJob(job, AssetTransferStatus::Completed, QString(), false);
	}

	void startCurrentFile(const std::shared_ptr<ActiveJob> &job) {
		if (!job || job->cancelRequested) {
			finishJob(job, AssetTransferStatus::Cancelled, QString(), true);
			return;
		}
		if (job->fileIndex >= job->request.files.size()) {
			commitAllFilesAndFinish(job);
			return;
		}

		const auto &spec = job->request.files[job->fileIndex];
		QString urlErr;
		if (!AssetInstaller::isSafeDownloadUrl(spec.url, &urlErr)) {
			finishJob(job, AssetTransferStatus::Failed, urlErr, true);
			return;
		}

		const QString targetDir = QFileInfo(spec.targetPath).absolutePath();
		QDir().mkpath(targetDir);
		const QString partPath = spec.targetPath + QStringLiteral(".part");
		if (!job->stagedPartPaths.contains(partPath)) {
			job->stagedPartPaths.push_back(partPath);
		}

		qint64 existingSize = 0;
		if (QFileInfo::exists(partPath)) {
			existingSize = QFileInfo(partPath).size();
			if (spec.expectedBytes > 0 && existingSize > spec.expectedBytes) {
				QFile::remove(partPath);
				existingSize = 0;
			}
		}

		auto file = std::make_shared<QFile>(partPath);
		const QIODevice::OpenMode mode = (existingSize > 0)
			? (QIODevice::WriteOnly | QIODevice::Append)
			: (QIODevice::WriteOnly | QIODevice::Truncate);
		if (!file->open(mode)) {
			finishJob(
				job,
				AssetTransferStatus::Failed,
				Spark::Tr(
					"Cannot open destination file for writing.",
					"Не удалось открыть файл для записи.",
					"Zieldatei konnte nicht zum Schreiben geöffnet werden."),
				false);
			return;
		}

		job->partFile = file;
		job->resumeOffset = existingSize;
		job->state.status = AssetTransferStatus::Downloading;
		job->state.currentFileIndex = job->fileIndex;
		publishState(job->state);

		QNetworkRequest req{ QUrl(spec.url) };
		req.setAttribute(
			QNetworkRequest::RedirectPolicyAttribute,
			QNetworkRequest::NoLessSafeRedirectPolicy);
		req.setHeader(
			QNetworkRequest::UserAgentHeader,
			QStringLiteral("SparkDesktop/3.1"));
		if (existingSize > 0) {
			req.setRawHeader(
				"Range",
				QByteArray("bytes=") + QByteArray::number(existingSize) + "-");
		}

		QNetworkReply *reply = network.get(req);
		job->reply = reply;

		QObject::connect(reply, &QNetworkReply::readyRead, [this, job, reply] {
			if (job->cancelRequested || !job->partFile) {
				return;
			}
			const int httpStatus = reply->attribute(
				QNetworkRequest::HttpStatusCodeAttribute).toInt();
			if (httpStatus >= 300) {
				return;
			}
			// If server ignored Range and returned 200 OK instead of 206 Partial Content,
			// rewind .part file so we do not append duplicate data.
			if (httpStatus == 200 && job->resumeOffset > 0) {
				job->partFile->close();
				if (job->partFile->open(QIODevice::WriteOnly | QIODevice::Truncate)) {
					job->resumeOffset = 0;
				}
			}
			const QByteArray chunk = reply->readAll();
			if (!chunk.isEmpty()) {
				job->partFile->write(chunk);
			}
		});

		QObject::connect(
			reply,
			&QNetworkReply::downloadProgress,
			[this, job, reply](qint64 received, qint64 total) {
				if (job->cancelRequested) {
					return;
				}
				const int httpStatus = reply->attribute(
					QNetworkRequest::HttpStatusCodeAttribute).toInt();
				if (httpStatus >= 300) {
					return;
				}
				const qint64 fileReceived = job->resumeOffset + received;
				job->state.bytesReceived = job->completedFilesBytes + fileReceived;
				if (total > 0 && job->state.bytesTotal < job->completedFilesBytes + job->resumeOffset + total) {
					job->state.bytesTotal = job->completedFilesBytes + job->resumeOffset + total;
				}
				publishState(job->state);
			});

		QObject::connect(reply, &QNetworkReply::finished, [this, job, reply] {
			const auto netErr = reply->error();
			const auto errStr = reply->errorString();
			const int httpStatus = reply->attribute(
				QNetworkRequest::HttpStatusCodeAttribute).toInt();
			const QUrl finalUrl = reply->url();

			if (job->partFile) {
				if (!job->cancelRequested
					&& netErr == QNetworkReply::NoError
					&& (httpStatus == 200 || httpStatus == 206)) {
					if (httpStatus == 200 && job->resumeOffset > 0) {
						job->partFile->close();
						if (job->partFile->open(QIODevice::WriteOnly | QIODevice::Truncate)) {
							job->resumeOffset = 0;
						}
					}
					const QByteArray tail = reply->readAll();
					if (!tail.isEmpty()) {
						job->partFile->write(tail);
					}
				}
				job->partFile->flush();
				job->partFile->close();
				job->partFile.reset();
			}

			job->reply = nullptr;
			reply->deleteLater();

			if (job->cancelRequested) {
				finishJob(job, AssetTransferStatus::Cancelled, QString(), true);
				return;
			}

			// Verify redirected final URL remained HTTPS and non-private.
			QString finalUrlErr;
			if (!AssetInstaller::isSafeDownloadUrl(finalUrl.toString(), &finalUrlErr)) {
				finishJob(job, AssetTransferStatus::Failed, finalUrlErr, true);
				return;
			}

			// Handle HTTP 416 Range Not Satisfiable (already fully downloaded .part).
			const auto &spec = job->request.files[job->fileIndex];
			const QString partPath = spec.targetPath + QStringLiteral(".part");
			const bool ok = (netErr == QNetworkReply::NoError
				&& (httpStatus == 200 || httpStatus == 206))
				|| (httpStatus == 416 && QFileInfo(partPath).size() > 0);

			if (!ok) {
				// Keep partial .part on transient network errors so user can retry & resume.
				finishJob(
					job,
					AssetTransferStatus::Failed,
					Spark::Tr(
						"Download failed (HTTP %1): %2",
						"Ошибка загрузки (HTTP %1): %2",
						"Download fehlgeschlagen (HTTP %1): %2")
						.arg(httpStatus)
						.arg(errStr),
					false);
				return;
			}

			job->completedFilesBytes += QFileInfo(partPath).size();
			job->fileIndex += 1;
			startCurrentFile(job);
		});
	}

	void pumpNext() {
		if (current || queue.empty()) {
			return;
		}
		current = queue.front();
		queue.pop_front();
		startCurrentFile(current);
	}
};

AssetInstaller &AssetInstaller::instance() {
	static AssetInstaller inst;
	return inst;
}

AssetInstaller::AssetInstaller()
: _impl(new Impl()) {
	if (auto *app = QCoreApplication::instance()) {
		QObject::connect(app, &QCoreApplication::aboutToQuit, [this] {
			cancelAll();
		});
	}
}

AssetInstaller::~AssetInstaller() {
	cancelAll();
	delete _impl;
	_impl = nullptr;
}

bool AssetInstaller::enqueue(
		AssetInstallRequest request,
		QString *outImmediateError) {
	if (request.id.trimmed().isEmpty() || request.files.isEmpty()) {
		if (outImmediateError) {
			*outImmediateError = Spark::Tr(
				"Invalid download request.",
				"Некорректный запрос на загрузку.",
				"Ungültige Download-Anforderung.");
		}
		return false;
	}
	if (isActive(request.id)) {
		return true;
	}

	qint64 totalExpected = 0;
	for (const auto &spec : request.files) {
		QString urlErr;
		if (!isSafeDownloadUrl(spec.url, &urlErr)) {
			if (outImmediateError) {
				*outImmediateError = urlErr;
			}
			return false;
		}
		totalExpected += std::max<qint64>(0, spec.expectedBytes);
	}

	const QString firstDir = QFileInfo(request.files.front().targetPath).absolutePath();
	const qint64 avail = availableDiskBytes(firstDir);
	const qint64 needed = totalExpected + std::max<qint64>(0, request.reserveFreeBytes);
	if (avail >= 0 && needed > 0 && avail < needed) {
		const double availGb = double(avail) / (1024.0 * 1024.0 * 1024.0);
		const double needGb = double(needed) / (1024.0 * 1024.0 * 1024.0);
		if (outImmediateError) {
			*outImmediateError = Spark::Tr(
				"Not enough free disk space (need %1 GB, available %2 GB).",
				"Недостаточно места на диске (нужно %1 ГБ, доступно %2 ГБ).",
				"Nicht genügend freier Speicherplatz (benötigt %1 GB, verfügbar %2 GB).")
				.arg(QString::number(needGb, 'f', 2))
				.arg(QString::number(availGb, 'f', 2));
		}
		return false;
	}

	auto job = std::make_shared<Impl::ActiveJob>();
	job->request = std::move(request);
	job->state.id = job->request.id;
	job->state.displayName = job->request.displayName;
	job->state.status = AssetTransferStatus::Queued;
	job->state.totalFiles = job->request.files.size();
	job->state.bytesTotal = totalExpected;

	_impl->publishState(job->state);
	_impl->queue.push_back(job);
	_impl->pumpNext();
	return true;
}

void AssetInstaller::cancel(const QString &id) {
	if (_impl->current && _impl->current->request.id == id) {
		_impl->current->cancelRequested = true;
		if (_impl->current->reply) {
			_impl->current->reply->abort();
		} else {
			_impl->finishJob(
				_impl->current,
				AssetTransferStatus::Cancelled,
				QString(),
				true);
		}
		return;
	}
	for (auto it = _impl->queue.begin(); it != _impl->queue.end(); ++it) {
		if ((*it)->request.id == id) {
			auto job = *it;
			_impl->queue.erase(it);
			job->cancelRequested = true;
			job->state.status = AssetTransferStatus::Cancelled;
			_impl->publishState(job->state);
			return;
		}
	}
}

void AssetInstaller::cancelAll() {
	while (!_impl->queue.empty()) {
		auto job = _impl->queue.front();
		_impl->queue.pop_front();
		job->cancelRequested = true;
		job->state.status = AssetTransferStatus::Cancelled;
		_impl->publishState(job->state);
	}
	if (_impl->current) {
		_impl->current->cancelRequested = true;
		if (_impl->current->reply) {
			_impl->current->reply->abort();
		}
	}
}

std::optional<AssetTransferState> AssetInstaller::state(const QString &id) const {
	std::lock_guard lock(_impl->mutex);
	const auto it = _impl->states.find(id);
	if (it == _impl->states.end()) {
		return std::nullopt;
	}
	return it->second;
}

bool AssetInstaller::isActive(const QString &id) const {
	const auto st = state(id);
	if (!st) {
		return false;
	}
	return st->status == AssetTransferStatus::Queued
		|| st->status == AssetTransferStatus::Downloading
		|| st->status == AssetTransferStatus::Verifying;
}

rpl::producer<AssetTransferState> AssetInstaller::stateChanges() {
	return _impl->changes.events();
}

} // namespace Spark
