#include "spark/storage/spark_archive_crypto.h"

#include "spark/storage/spark_database.h"
#include "spark/spark_settings.h"
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QSaveFile>
#if defined(Q_OS_WIN)
#include <windows.h>
#include <wincrypt.h>
#endif

#include <sqlite3.h>

#include <openssl/core_names.h>
#include <openssl/evp.h>
#include <openssl/kdf.h>
#include <openssl/params.h>
#include <openssl/rand.h>

#include <QtCore/QMutex>
#include <QtCore/QMutexLocker>

#include <array>
#include <vector>

namespace Spark::ArchiveCrypto {
namespace {

QMutex PassphraseMutex;
QByteArray Passphrase;
QMutex DatabaseKeyMutex;
QByteArray DatabaseKey;

QByteArray ToHex(const QByteArray &bytes) {
	return bytes.toHex();
}

QByteArray Utf8(const QString &value) {
	return value.toUtf8();
}

} // namespace

void setPassphrase(const QString &passphrase) {
	const QMutexLocker locker(&PassphraseMutex);
	Passphrase = Utf8(passphrase);
}

void clearPassphrase() {
	const QMutexLocker locker(&PassphraseMutex);
	Passphrase.fill('\0');
	Passphrase.clear();
}

bool hasPassphrase() {
	const QMutexLocker locker(&PassphraseMutex);
	return !Passphrase.isEmpty();
}

QByteArray passphraseCopy() {
	const QMutexLocker locker(&PassphraseMutex);
	return Passphrase;
}

QByteArray randomBytes(int length) {
	QByteArray result(length, Qt::Uninitialized);
	if (length <= 0) {
		return {};
	}
	if (RAND_bytes(reinterpret_cast<unsigned char *>(result.data()), length) != 1) {
		return {};
	}
	return result;
}

QByteArray deriveKey(
		const QByteArray &passphrase,
		const QByteArray &salt,
		int keyLength) {
	if (keyLength <= 0 || passphrase.isEmpty() || salt.isEmpty()) {
		return {};
	}

	// Preferred: Argon2id (OpenSSL >= 3.2).
	auto *kdf = EVP_KDF_fetch(nullptr, "ARGON2ID", nullptr);
	if (kdf) {
		auto *ctx = EVP_KDF_CTX_new(kdf);
		EVP_KDF_free(kdf);
		QByteArray key(keyLength, Qt::Uninitialized);
		unsigned int memCost = kArgon2MemoryKiB;
		unsigned int iterations = kArgon2Iterations;
		unsigned int lanes = 1;
		std::array<OSSL_PARAM, 6> params{{
			OSSL_PARAM_construct_octet_string(
				OSSL_KDF_PARAM_PASSWORD,
				const_cast<char *>(passphrase.data()),
				static_cast<std::size_t>(passphrase.size())),
			OSSL_PARAM_construct_octet_string(
				OSSL_KDF_PARAM_SALT,
				const_cast<char *>(salt.data()),
				static_cast<std::size_t>(salt.size())),
			OSSL_PARAM_construct_uint(OSSL_KDF_PARAM_ARGON2_MEMCOST, &memCost),
#if defined(OSSL_KDF_PARAM_ARGON2_ITERS)
			OSSL_PARAM_construct_uint(OSSL_KDF_PARAM_ARGON2_ITERS, &iterations),
#else
			// OpenSSL 3.5 removed the Argon2-specific iteration parameter from
			// core_names.h; the KDF now takes the generic iteration name.
			OSSL_PARAM_construct_uint(OSSL_KDF_PARAM_ITER, &iterations),
#endif
			OSSL_PARAM_construct_uint(OSSL_KDF_PARAM_ARGON2_LANES, &lanes),
			OSSL_PARAM_construct_end(),
		}};
		const auto ok = ctx
			&& EVP_KDF_derive(
				ctx,
				reinterpret_cast<unsigned char *>(key.data()),
				static_cast<std::size_t>(keyLength),
				params.data()) > 0;
		EVP_KDF_CTX_free(ctx);
		if (ok) {
			return key;
		}
	}

	// Fallback for OpenSSL 3.0/3.1: PBKDF2-HMAC-SHA256, 600000 iterations.
	QByteArray key(keyLength, Qt::Uninitialized);
	const auto iterations = 600000;
	if (PKCS5_PBKDF2_HMAC(
			passphrase.constData(),
			passphrase.size(),
			reinterpret_cast<const unsigned char *>(salt.constData()),
			salt.size(),
			iterations,
			EVP_sha256(),
			keyLength,
			reinterpret_cast<unsigned char *>(key.data())) == 1) {
		return key;
	}
	return {};
}

QByteArray loadOrCreateSalt(const QString &metaKey) {
	auto salt = Storage::archiveMeta(metaKey);
	if (salt.size() == kSaltLength) {
		return salt;
	}
	salt = randomBytes(kSaltLength);
	if (salt.size() != kSaltLength) {
		return {};
	}
	Storage::setArchiveMeta(metaKey, salt);
	return salt;
}

QByteArray protectedDatabaseKey() {
	const auto locker = QMutexLocker(&DatabaseKeyMutex);
	if (DatabaseKey.size() == kKeyLength) {
		return DatabaseKey;
	}
#if defined(Q_OS_WIN)
	const auto basePath = QFileInfo(SparkSettings::appDataDir()).absoluteFilePath();
	const auto keyPath = QFileInfo(basePath + u"/tdata/archive-key.dpapi"_q).absoluteFilePath();
	if (!keyPath.startsWith(basePath + u"/"_q)) {
		return {};
	}
	QDir().mkpath(QFileInfo(keyPath).absolutePath());
	const auto entropyBytes = QByteArray("SparkDesktop/archive-key/v2");
	auto entropy = DATA_BLOB{ DWORD(entropyBytes.size()),
		reinterpret_cast<BYTE*>(const_cast<char*>(entropyBytes.constData())) };
	if (QFile::exists(keyPath)) {
		auto file = QFile(keyPath);
		if (!file.open(QIODevice::ReadOnly) || file.size() > 16384) {
			return {};
		}
		const auto wrapped = file.readAll();
		auto input = DATA_BLOB{ DWORD(wrapped.size()),
			reinterpret_cast<BYTE*>(const_cast<char*>(wrapped.constData())) };
		auto output = DATA_BLOB{};
		if (!CryptUnprotectData(&input, nullptr, &entropy, nullptr, nullptr,
			CRYPTPROTECT_UI_FORBIDDEN, &output)) {
			return {};
		}
		const auto plain = QByteArray(reinterpret_cast<const char*>(output.pbData),
			int(output.cbData));
		SecureZeroMemory(output.pbData, output.cbData);
		LocalFree(output.pbData);
		if (plain.size() != kKeyLength) {
			return {};
		}
		DatabaseKey = plain;
		return DatabaseKey;
	}
	const auto key = randomBytes(kKeyLength);
	if (key.size() != kKeyLength) {
		return {};
	}
	auto input = DATA_BLOB{ DWORD(key.size()),
		reinterpret_cast<BYTE*>(const_cast<char*>(key.constData())) };
	auto output = DATA_BLOB{};
	if (!CryptProtectData(&input, L"Spark archive key", &entropy, nullptr,
		nullptr, CRYPTPROTECT_UI_FORBIDDEN, &output)) {
		return {};
	}
	const auto wrapped = QByteArray(reinterpret_cast<const char*>(output.pbData),
		int(output.cbData));
	LocalFree(output.pbData);
	auto file = QSaveFile(keyPath);
	if (!file.open(QIODevice::WriteOnly)
		|| file.write(wrapped) != wrapped.size()
		|| !file.commit()) {
		return {};
	}
	DatabaseKey = key;
	return DatabaseKey;
#else
	return {};
#endif
}

void clearDatabaseKey() {
	const auto locker = QMutexLocker(&DatabaseKeyMutex);
	DatabaseKey.fill('\0');
	DatabaseKey.clear();
}

bool applyDatabaseKey(sqlite3 *db) {
#if defined(SPARK_HAS_SQLCIPHER) && SPARK_HAS_SQLCIPHER
	if (!db) {
		return false;
	}
	sqlite3_stmt *statement = nullptr;
	const auto cipherAvailable = sqlite3_prepare_v2(db, "PRAGMA cipher_version", -1,
		&statement, nullptr) == SQLITE_OK
		&& sqlite3_step(statement) == SQLITE_ROW
		&& sqlite3_column_bytes(statement, 0) > 0;
	sqlite3_finalize(statement);
	if (!cipherAvailable) {
		return false;
	}
	const auto key = protectedDatabaseKey();
	if (key.size() != kKeyLength) {
		return false;
	}
	const auto sql = u"PRAGMA key = \"x'%1'\";"_q.arg(QString::fromLatin1(key.toHex())).toUtf8();
	if (!Database::exec(db, std::string_view(sql.constData(), sql.size()))) {
		return false;
	}
	return Database::exec(db, "SELECT count(*) FROM sqlite_master;");
#else
	Q_UNUSED(db);
	return false;
#endif
}

Ciphertext encryptBuffer(const QByteArray &plain, const QByteArray &key) {
	Ciphertext result;
	if (key.size() != kKeyLength) {
		return result;
	}
	result.nonce = randomBytes(kGcmNonceLength);
	if (result.nonce.size() != kGcmNonceLength) {
		return {};
	}
	auto *ctx = EVP_CIPHER_CTX_new();
	if (!ctx) {
		return {};
	}
	std::vector<unsigned char> cipher(static_cast<std::size_t>(plain.size()));
	std::array<unsigned char, kGcmTagLength> tag{};
	int written = 0;
	const auto ok = EVP_EncryptInit_ex(ctx, EVP_aes_256_gcm(), nullptr, nullptr, nullptr) == 1
		&& EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_IVLEN, kGcmNonceLength, nullptr) == 1
		&& EVP_EncryptInit_ex(
			ctx,
			nullptr,
			nullptr,
			reinterpret_cast<const unsigned char *>(key.constData()),
			reinterpret_cast<const unsigned char *>(result.nonce.constData())) == 1
		&& EVP_EncryptUpdate(
			ctx,
			cipher.data(),
			&written,
			reinterpret_cast<const unsigned char *>(plain.constData()),
			static_cast<int>(plain.size())) == 1;
	int finalWritten = 0;
	if (ok) {
		EVP_EncryptFinal_ex(ctx, cipher.data() + written, &finalWritten);
		EVP_CIPHER_CTX_ctrl(
			ctx, EVP_CTRL_GCM_GET_TAG, kGcmTagLength, tag.data());
	}
	EVP_CIPHER_CTX_free(ctx);
	if (!ok) {
		return {};
	}
	result.payload = QByteArray(
		reinterpret_cast<const char *>(cipher.data()), written + finalWritten);
	result.tag = QByteArray(
		reinterpret_cast<const char *>(tag.data()), kGcmTagLength);
	return result;
}

QByteArray decryptBuffer(const Ciphertext &cipher, const QByteArray &key) {
	if (key.size() != kKeyLength
		|| cipher.nonce.size() != kGcmNonceLength
		|| cipher.tag.size() != kGcmTagLength) {
		return {};
	}
	auto *ctx = EVP_CIPHER_CTX_new();
	if (!ctx) {
		return {};
	}
	std::vector<unsigned char> plain(
		static_cast<std::size_t>(cipher.payload.size()));
	int written = 0;
	const auto ok = EVP_DecryptInit_ex(ctx, EVP_aes_256_gcm(), nullptr, nullptr, nullptr) == 1
		&& EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_IVLEN, kGcmNonceLength, nullptr) == 1
		&& EVP_DecryptInit_ex(
			ctx,
			nullptr,
			nullptr,
			reinterpret_cast<const unsigned char *>(key.constData()),
			reinterpret_cast<const unsigned char *>(cipher.nonce.constData())) == 1
		&& EVP_DecryptUpdate(
			ctx,
			plain.data(),
			&written,
			reinterpret_cast<const unsigned char *>(cipher.payload.constData()),
			static_cast<int>(cipher.payload.size())) == 1;
	if (ok) {
		EVP_CIPHER_CTX_ctrl(
			ctx,
			EVP_CTRL_GCM_SET_TAG,
			kGcmTagLength,
			const_cast<char *>(cipher.tag.constData()));
	}
	int finalWritten = 0;
	const auto verified = ok
		&& EVP_DecryptFinal_ex(ctx, plain.data() + written, &finalWritten) == 1;
	EVP_CIPHER_CTX_free(ctx);
	if (!verified) {
		return {};
	}
	return QByteArray(
		reinterpret_cast<const char *>(plain.data()), written + finalWritten);
}

QByteArray mediaVaultKey() {
	if (!hasPassphrase()) {
		return {};
	}
	return deriveKey(
		passphraseCopy(),
		loadOrCreateSalt(QStringLiteral("media_salt")));
}

} // namespace Spark::ArchiveCrypto
