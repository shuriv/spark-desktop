// Spark Desktop - encrypted archive and media helpers.
// Windows archive keys are random and persisted only as DPAPI-wrapped blobs.
#pragma once

#include <QtCore/QByteArray>
#include <QtCore/QString>

struct sqlite3;

namespace Spark::ArchiveCrypto {

inline constexpr int kSaltLength = 16;
inline constexpr int kKeyLength = 32;  // AES-256
inline constexpr int kGcmTagLength = 16;
inline constexpr int kGcmNonceLength = 12;
inline constexpr int kArgon2MemoryKiB = 65536;
inline constexpr int kArgon2Iterations = 3;

// Called by the upstream Core::PasscodeLock hook whenever the passcode is set,
// changed or cleared. The value is held only in process memory.
void setPassphrase(const QString &passphrase);
void clearPassphrase();
[[nodiscard]] bool hasPassphrase();

[[nodiscard]] QByteArray randomBytes(int length);

// Argon2id via OpenSSL >= 3.2 EVP_KDF. Falls back to PBKDF2-HMAC-SHA256 with
// 600000 iterations when the provider is unavailable (OpenSSL 3.0/3.1).
[[nodiscard]] QByteArray deriveKey(
	const QByteArray &passphrase,
	const QByteArray &salt,
	int keyLength = kKeyLength);

// Persistent salt/nonce material lives in spark_archive_meta; it is not secret.
[[nodiscard]] QByteArray loadOrCreateSalt(const QString &metaKey);

// Applies `PRAGMA key = "x'...'"` on a SQLCipher build. Plain SQLite ignores
// the pragma; the media vault is still protected by encryptBuffer().
[[nodiscard]] QByteArray protectedDatabaseKey();
void clearDatabaseKey();
[[nodiscard]] bool applyDatabaseKey(sqlite3 *db);

struct Ciphertext {
	QByteArray nonce;
	QByteArray tag;
	QByteArray payload;
};

[[nodiscard]] Ciphertext encryptBuffer(
	const QByteArray &plain,
	const QByteArray &key);
[[nodiscard]] QByteArray decryptBuffer(
	const Ciphertext &cipher,
	const QByteArray &key);

[[nodiscard]] QByteArray mediaVaultKey();

} // namespace Spark::ArchiveCrypto
