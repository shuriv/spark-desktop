#include "spark/features/spark_media_radar.h"

#include "spark/spark_async.h"
#include "spark/spark_settings.h"
#include "spark/storage/spark_database.h"

#include <sqlite3.h>

#include <QtCore/QDateTime>
#include <QtCore/QRegularExpression>
#include <QtCore/QSettings>
#include <QtCore/QVariant>

#include <rpl/event_stream.h>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace Spark {
namespace {

constexpr auto kSettingsGroup = "SparkDesktop";
constexpr auto kMaxProtocolMediaDcCount = 16;
constexpr std::size_t kMaxRadarHitsRing = 500;

constexpr auto kKeyWindowBackdrop = "Media.WindowBackdrop";
constexpr auto kKeyCustomMonoFont = "Media.CustomMonoFont";
constexpr auto kKeyDownloadSpeedPreset = "Media.DownloadSpeedPreset";
constexpr auto kKeyRadarEnabled = "Radar.Enabled";
constexpr auto kKeyRadarTrackMentions = "Radar.TrackMentions";
constexpr auto kKeyRadarToastEnabled = "Radar.ToastEnabled";

constexpr std::string_view kMediaRadarSchema = R"sql(
CREATE TABLE IF NOT EXISTS spark_local_favorites (
    account_id INTEGER NOT NULL,
    kind INTEGER NOT NULL,
    doc_id INTEGER NOT NULL,
    doc_blob BLOB NOT NULL,
    added_at INTEGER NOT NULL,
    PRIMARY KEY (account_id, kind, doc_id)
);
CREATE INDEX IF NOT EXISTS idx_spark_local_favorites_acct_kind
    ON spark_local_favorites(account_id, kind, added_at DESC);

CREATE TABLE IF NOT EXISTS spark_radar_rules (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    pattern TEXT NOT NULL UNIQUE,
    is_regex INTEGER NOT NULL DEFAULT 0,
    enabled INTEGER NOT NULL DEFAULT 1
);

CREATE TABLE IF NOT EXISTS spark_radar_hits (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    account_id INTEGER NOT NULL,
    peer_id INTEGER NOT NULL,
    msg_id INTEGER NOT NULL,
    peer_name TEXT NOT NULL,
    sender_name TEXT NOT NULL,
    matched_rule TEXT NOT NULL,
    message_text TEXT NOT NULL,
    msg_date INTEGER NOT NULL,
    UNIQUE(account_id, peer_id, msg_id)
);
CREATE INDEX IF NOT EXISTS idx_spark_radar_hits_acct
    ON spark_radar_hits(account_id, msg_date DESC, id DESC);
)sql";

[[nodiscard]] std::int64_t nowUnix() {
	return static_cast<std::int64_t>(QDateTime::currentSecsSinceEpoch());
}

[[nodiscard]] QString settingsFilePath() {
	if (!qEnvironmentVariable("SPARK_PROFILE_DIR").isEmpty()) {
		return SparkSettings::appDataDir() + QStringLiteral("/settings.ini");
	}
	return QSettings(
		QSettings::IniFormat,
		QSettings::UserScope,
		QStringLiteral("SparkDesktop"),
		QStringLiteral("Spark")).fileName();
}

struct SettingsStore {
	std::mutex mutex;
	QSettings store;

	SettingsStore()
	: store(settingsFilePath(), QSettings::IniFormat) {
		store.beginGroup(QString::fromUtf8(kSettingsGroup));
	}
};

SettingsStore &settingsStore() {
	static SettingsStore instance;
	return instance;
}

template <typename T>
[[nodiscard]] T readSetting(const QString &key, const T &fallback) {
	auto &s = settingsStore();
	const std::lock_guard lock(s.mutex);
	const QVariant stored = s.store.value(key, QVariant::fromValue(fallback));
	return stored.value<T>();
}

template <typename T>
void writeSetting(const QString &key, const T &value) {
	{
		auto &s = settingsStore();
		const std::lock_guard lock(s.mutex);
		s.store.setValue(key, QVariant::fromValue(value));
		s.store.sync();
	}
	SparkSettings::publish(key);
}

class Statement final {
public:
	Statement(sqlite3 *db, std::string_view sql) {
		_ok = db
			&& sqlite3_prepare_v2(
				db,
				sql.data(),
				static_cast<int>(sql.size()),
				&_stmt,
				nullptr) == SQLITE_OK;
	}

	Statement(const Statement &) = delete;
	Statement &operator=(const Statement &) = delete;

	~Statement() {
		if (_stmt) {
			sqlite3_finalize(_stmt);
		}
	}

	[[nodiscard]] bool ok() const noexcept {
		return _ok && _stmt != nullptr;
	}

	[[nodiscard]] bool bindInt(int index, std::int64_t value) {
		return sqlite3_bind_int64(
			_stmt,
			index,
			static_cast<sqlite3_int64>(value)) == SQLITE_OK;
	}

	[[nodiscard]] bool bindBool(int index, bool value) {
		return bindInt(index, value ? 1 : 0);
	}

	[[nodiscard]] bool bindText(int index, const QString &value) {
		const auto utf8 = value.toUtf8();
		return sqlite3_bind_text(
			_stmt,
			index,
			utf8.constData(),
			utf8.size(),
			SQLITE_TRANSIENT) == SQLITE_OK;
	}

	[[nodiscard]] bool bindBlob(int index, const QByteArray &value) {
		return sqlite3_bind_blob(
			_stmt,
			index,
			value.isEmpty() ? "" : value.constData(),
			value.size(),
			SQLITE_TRANSIENT) == SQLITE_OK;
	}

	[[nodiscard]] bool stepDone() {
		return sqlite3_step(_stmt) == SQLITE_DONE;
	}

	[[nodiscard]] bool stepRow() {
		return sqlite3_step(_stmt) == SQLITE_ROW;
	}

	[[nodiscard]] std::int64_t columnInt(int index) const {
		return static_cast<std::int64_t>(sqlite3_column_int64(_stmt, index));
	}

	[[nodiscard]] QString columnString(int index) const {
		const auto *text = reinterpret_cast<const char *>(
			sqlite3_column_text(_stmt, index));
		const auto size = sqlite3_column_bytes(_stmt, index);
		return text ? QString::fromUtf8(text, size) : QString();
	}

	[[nodiscard]] QByteArray columnBlob(int index) const {
		const auto *data = static_cast<const char *>(
			sqlite3_column_blob(_stmt, index));
		const auto size = sqlite3_column_bytes(_stmt, index);
		return (data && size > 0) ? QByteArray(data, size) : QByteArray();
	}

private:
	sqlite3_stmt *_stmt = nullptr;
	bool _ok = false;
};

[[nodiscard]] bool ensureTables(sqlite3 *db) {
	return Database::execScript(db, kMediaRadarSchema);
}

[[nodiscard]] QRegularExpression compileRadarRegex(const QString &pattern) {
	return QRegularExpression(
		pattern,
		QRegularExpression::CaseInsensitiveOption
			| QRegularExpression::UseUnicodePropertiesOption);
}

struct FavoriteKey {
	AccountId accountId = 0;
	int kind = 0;
	std::uint64_t documentId = 0;

	[[nodiscard]] bool operator==(const FavoriteKey &o) const noexcept {
		return accountId == o.accountId
			&& kind == o.kind
			&& documentId == o.documentId;
	}
};

struct FavoriteKeyHash {
	[[nodiscard]] std::size_t operator()(const FavoriteKey &k) const noexcept {
		auto h = mix64(static_cast<std::uint64_t>(k.accountId));
		h ^= mix64(static_cast<std::uint64_t>(k.kind) + 0x9E3779B9ULL);
		h ^= mix64(k.documentId + 0x85EBCA6BULL);
		return static_cast<std::size_t>(h);
	}
};

struct CompiledRadarRule {
	RadarRule rule;
	QRegularExpression regex;
};

struct RadarState {
	RadarState() {
		// Ensure Database singleton outlives this state during static teardown.
		(void)Database::instance();
	}

	// opMutex serializes SQLite+RAM mutations. cacheMutex only guards RAM
	// containers and is NEVER held across Database::withHandle() or rpl fires.
	std::mutex opMutex;
	std::mutex cacheMutex;
	AsyncQueue asyncWriter;

	std::atomic<bool> loaded{ false };
	std::atomic<int> downloadSpeedPresetCache{ -1 };
	std::atomic<int> radarEnabledCache{ -1 };
	std::atomic<int> radarTrackMentionsCache{ -1 };
	std::atomic<int> radarToastEnabledCache{ -1 };
	std::int64_t fallbackId = 0;

	std::unordered_map<FavoriteKey, LocalFavoriteEntry, FavoriteKeyHash> favorites;
	std::vector<CompiledRadarRule> rules;
	std::deque<RadarHit> hits; // front = newest
	std::unordered_set<PeerMsgKey> hitKeys;

	rpl::event_stream<> localFavoritesChangedStream;
	rpl::event_stream<RadarHit> radarHitRecordedStream;
	rpl::event_stream<> radarChangedStream;
};

RadarState &state() {
	static RadarState instance;
	return instance;
}

[[nodiscard]] std::int64_t nextFallbackIdLocked(RadarState &s) {
	return --s.fallbackId;
}

[[nodiscard]] WindowBackdropMaterial clampBackdrop(int raw) {
	const auto clamped = std::clamp(
		raw,
		static_cast<int>(WindowBackdropMaterial::Default),
		static_cast<int>(WindowBackdropMaterial::MicaAlt));
	return static_cast<WindowBackdropMaterial>(clamped);
}

[[nodiscard]] DownloadSpeedPreset clampSpeedPreset(int raw) {
	const auto clamped = std::clamp(
		raw,
		static_cast<int>(DownloadSpeedPreset::Standard),
		static_cast<int>(DownloadSpeedPreset::Turbo));
	return static_cast<DownloadSpeedPreset>(clamped);
}

[[nodiscard]] int clampFavoriteKind(int raw) {
	return std::clamp(
		raw,
		static_cast<int>(LocalFavoriteKind::Sticker),
		static_cast<int>(LocalFavoriteKind::Gif));
}

void pushHitToRingLocked(RadarState &s, RadarHit hit) {
	const PeerMsgKey key{ hit.accountId, hit.peerId, hit.msgId };
	if (s.hitKeys.find(key) != s.hitKeys.end()) {
		return;
	}
	while (s.hits.size() >= kMaxRadarHitsRing) {
		const auto &oldest = s.hits.back();
		s.hitKeys.erase(PeerMsgKey{
			oldest.accountId,
			oldest.peerId,
			oldest.msgId,
		});
		s.hits.pop_back();
	}
	s.hitKeys.insert(key);
	s.hits.push_front(std::move(hit));
}

[[nodiscard]] bool matchesQuery(const RadarHit &hit, const QString &needle) {
	if (needle.isEmpty()) {
		return true;
	}
	return hit.peerName.contains(needle, Qt::CaseInsensitive)
		|| hit.senderName.contains(needle, Qt::CaseInsensitive)
		|| hit.matchedRule.contains(needle, Qt::CaseInsensitive)
		|| hit.messageText.contains(needle, Qt::CaseInsensitive);
}

} // namespace

// ---------------------------------------------------------------------------
// Lifecycle / cache loading
// ---------------------------------------------------------------------------

void MediaRadar::ensureLoaded() {
	if (state().loaded.load(std::memory_order_acquire)) {
		return;
	}
	if (!Database::instance().isOpen()) {
		return;
	}
	reloadFromDatabase();
}

void MediaRadar::reloadFromDatabase() {
	auto &s = state();
	if (!Database::instance().isOpen()) {
		s.loaded.store(false, std::memory_order_release);
		return;
	}

	s.asyncWriter.drain();

	std::unordered_map<FavoriteKey, LocalFavoriteEntry, FavoriteKeyHash> loadedFavorites;
	std::vector<CompiledRadarRule> loadedRules;
	std::deque<RadarHit> loadedHits;
	std::unordered_set<PeerMsgKey> loadedHitKeys;
	bool dbOk = false;

	{
		const std::lock_guard opLock(s.opMutex);
		if (!Database::instance().isOpen()) {
			s.loaded.store(false, std::memory_order_release);
			return;
		}
		dbOk = Database::instance().withHandle<bool>([&](sqlite3 *db) {
			if (!db || !ensureTables(db)) {
				return false;
			}

			{
				Statement stmt(db,
					"SELECT account_id, kind, doc_id, doc_blob, added_at "
					"FROM spark_local_favorites ORDER BY added_at DESC;");
				if (!stmt.ok()) {
					return false;
				}
				while (stmt.stepRow()) {
					LocalFavoriteEntry entry;
					entry.accountId = static_cast<AccountId>(stmt.columnInt(0));
					const auto kindInt = clampFavoriteKind(
						static_cast<int>(stmt.columnInt(1)));
					entry.kind = static_cast<LocalFavoriteKind>(kindInt);
					entry.documentId = static_cast<std::uint64_t>(stmt.columnInt(2));
					entry.serializedDocument = stmt.columnBlob(3);
					entry.addedAt = stmt.columnInt(4);
					if (entry.accountId != 0 && entry.documentId != 0) {
						loadedFavorites.emplace(
							FavoriteKey{ entry.accountId, kindInt, entry.documentId },
							std::move(entry));
					}
				}
			}

			{
				Statement stmt(db,
					"SELECT id, pattern, is_regex, enabled "
					"FROM spark_radar_rules ORDER BY id ASC;");
				if (!stmt.ok()) {
					return false;
				}
				while (stmt.stepRow()) {
					CompiledRadarRule item;
					item.rule.id = stmt.columnInt(0);
					item.rule.pattern = stmt.columnString(1);
					item.rule.isRegex = stmt.columnInt(2) != 0;
					item.rule.enabled = stmt.columnInt(3) != 0;
					if (item.rule.isRegex) {
						item.regex = compileRadarRegex(item.rule.pattern);
					}
					loadedRules.push_back(std::move(item));
				}
			}

			{
				Statement stmt(db,
					"SELECT id, account_id, peer_id, msg_id, peer_name, sender_name, "
					"matched_rule, message_text, msg_date "
					"FROM spark_radar_hits ORDER BY msg_date DESC, id DESC LIMIT ?;");
				if (!stmt.ok()
					|| !stmt.bindInt(1, static_cast<std::int64_t>(kMaxRadarHitsRing))) {
					return false;
				}
				while (stmt.stepRow()) {
					RadarHit hit;
					hit.id = stmt.columnInt(0);
					hit.accountId = static_cast<AccountId>(stmt.columnInt(1));
					hit.peerId = static_cast<PeerId>(stmt.columnInt(2));
					hit.msgId = static_cast<MsgId>(stmt.columnInt(3));
					hit.peerName = stmt.columnString(4);
					hit.senderName = stmt.columnString(5);
					hit.matchedRule = stmt.columnString(6);
					hit.messageText = stmt.columnString(7);
					hit.msgDate = stmt.columnInt(8);
					if (hit.accountId != 0 && hit.peerId != 0 && hit.msgId != 0) {
						const PeerMsgKey key{ hit.accountId, hit.peerId, hit.msgId };
						if (loadedHitKeys.insert(key).second) {
							loadedHits.push_back(std::move(hit));
						}
					}
				}
			}

			return true;
		});

		if (dbOk) {
			const std::lock_guard cacheLock(s.cacheMutex);
			s.favorites = std::move(loadedFavorites);
			s.rules = std::move(loadedRules);
			s.hits = std::move(loadedHits);
			s.hitKeys = std::move(loadedHitKeys);
			s.loaded.store(true, std::memory_order_release);
		}
	}

	if (dbOk) {
		s.localFavoritesChangedStream.fire({});
		s.radarChangedStream.fire({});
	}
}

// ---------------------------------------------------------------------------
// #9 Appearance Material & Custom Monospace Font
// ---------------------------------------------------------------------------

WindowBackdropMaterial MediaRadar::windowBackdropMaterial() {
	const auto raw = readSetting<int>(
		QString::fromUtf8(kKeyWindowBackdrop),
		static_cast<int>(WindowBackdropMaterial::Default));
	return clampBackdrop(raw);
}

void MediaRadar::setWindowBackdropMaterial(WindowBackdropMaterial value) {
	const auto clamped = clampBackdrop(static_cast<int>(value));
	writeSetting<int>(
		QString::fromUtf8(kKeyWindowBackdrop),
		static_cast<int>(clamped));
}

QString MediaRadar::customMonoFontFamily() {
	return readSetting<QString>(
		QString::fromUtf8(kKeyCustomMonoFont),
		QString());
}

void MediaRadar::setCustomMonoFontFamily(const QString &family) {
	writeSetting<QString>(
		QString::fromUtf8(kKeyCustomMonoFont),
		family.trimmed());
}

// ---------------------------------------------------------------------------
// #43 Parallel Chunk Download Concurrency
// ---------------------------------------------------------------------------

DownloadSpeedPreset MediaRadar::downloadSpeedPreset() {
	auto &s = state();
	const auto cached = s.downloadSpeedPresetCache.load(std::memory_order_acquire);
	if (cached >= 0) {
		return clampSpeedPreset(cached);
	}
	const auto raw = readSetting<int>(
		QString::fromUtf8(kKeyDownloadSpeedPreset),
		static_cast<int>(DownloadSpeedPreset::Standard));
	const auto clamped = clampSpeedPreset(raw);
	s.downloadSpeedPresetCache.store(
		static_cast<int>(clamped),
		std::memory_order_release);
	return clamped;
}

void MediaRadar::setDownloadSpeedPreset(DownloadSpeedPreset value) {
	const auto clamped = clampSpeedPreset(static_cast<int>(value));
	state().downloadSpeedPresetCache.store(
		static_cast<int>(clamped),
		std::memory_order_release);
	writeSetting<int>(
		QString::fromUtf8(kKeyDownloadSpeedPreset),
		static_cast<int>(clamped));
}

int MediaRadar::maxDownloadSessions() {
	int count = 8;
	switch (downloadSpeedPreset()) {
	case DownloadSpeedPreset::Standard: count = 8; break;
	case DownloadSpeedPreset::Fast: count = 12; break;
	case DownloadSpeedPreset::Turbo: count = 16; break;
	}
	return std::clamp(count, 1, kMaxProtocolMediaDcCount);
}

int MediaRadar::startDownloadSessions() {
	int count = 1;
	switch (downloadSpeedPreset()) {
	case DownloadSpeedPreset::Standard: count = 1; break;
	case DownloadSpeedPreset::Fast: count = 2; break;
	case DownloadSpeedPreset::Turbo: count = 4; break;
	}
	return std::clamp(count, 1, maxDownloadSessions());
}

int MediaRadar::startWaitedParts() {
	switch (downloadSpeedPreset()) {
	case DownloadSpeedPreset::Standard: return 4;
	case DownloadSpeedPreset::Fast: return 6;
	case DownloadSpeedPreset::Turbo: return 8;
	}
	return 4;
}

// ---------------------------------------------------------------------------
// #30 Extra Local Favorite Stickers & GIFs
// ---------------------------------------------------------------------------

bool MediaRadar::isLocalFavorite(
		AccountId accountId,
		LocalFavoriteKind kind,
		std::uint64_t documentId) {
	if (!accountId || !documentId) {
		return false;
	}
	ensureLoaded();
	auto &s = state();
	const FavoriteKey key{ accountId, static_cast<int>(kind), documentId };
	const std::lock_guard lock(s.cacheMutex);
	return s.favorites.find(key) != s.favorites.end();
}

void MediaRadar::addLocalFavorite(
		AccountId accountId,
		LocalFavoriteKind kind,
		std::uint64_t documentId,
		const QByteArray &serializedDocument) {
	if (!accountId || !documentId) {
		return;
	}
	ensureLoaded();
	auto &s = state();
	const auto kindInt = clampFavoriteKind(static_cast<int>(kind));
	const auto clampedKind = static_cast<LocalFavoriteKind>(kindInt);
	const auto addedAt = nowUnix();

	{
		const std::lock_guard opLock(s.opMutex);
		if (Database::instance().isOpen()) {
			(void)Database::instance().withHandle<bool>([&](sqlite3 *db) {
				if (!db || !ensureTables(db)) {
					return false;
				}
				Statement stmt(db,
					"INSERT INTO spark_local_favorites("
					"account_id, kind, doc_id, doc_blob, added_at) "
					"VALUES(?,?,?,?,?) "
					"ON CONFLICT(account_id, kind, doc_id) DO UPDATE SET "
					"doc_blob = excluded.doc_blob, "
					"added_at = excluded.added_at;");
				return stmt.ok()
					&& stmt.bindInt(1, static_cast<std::int64_t>(accountId))
					&& stmt.bindInt(2, static_cast<std::int64_t>(kindInt))
					&& stmt.bindInt(3, static_cast<std::int64_t>(documentId))
					&& stmt.bindBlob(4, serializedDocument)
					&& stmt.bindInt(5, addedAt)
					&& stmt.stepDone();
			});
		}

		LocalFavoriteEntry entry;
		entry.accountId = accountId;
		entry.kind = clampedKind;
		entry.documentId = documentId;
		entry.serializedDocument = serializedDocument;
		entry.addedAt = addedAt;

		const std::lock_guard cacheLock(s.cacheMutex);
		s.favorites[FavoriteKey{ accountId, kindInt, documentId }] = std::move(entry);
	}

	s.localFavoritesChangedStream.fire({});
}

void MediaRadar::removeLocalFavorite(
		AccountId accountId,
		LocalFavoriteKind kind,
		std::uint64_t documentId) {
	if (!accountId || !documentId) {
		return;
	}
	ensureLoaded();
	auto &s = state();
	const auto kindInt = clampFavoriteKind(static_cast<int>(kind));
	auto changed = false;

	{
		const std::lock_guard opLock(s.opMutex);
		if (Database::instance().isOpen()) {
			(void)Database::instance().withHandle<bool>([&](sqlite3 *db) {
				if (!db || !ensureTables(db)) {
					return false;
				}
				Statement stmt(db,
					"DELETE FROM spark_local_favorites "
					"WHERE account_id = ? AND kind = ? AND doc_id = ?;");
				return stmt.ok()
					&& stmt.bindInt(1, static_cast<std::int64_t>(accountId))
					&& stmt.bindInt(2, static_cast<std::int64_t>(kindInt))
					&& stmt.bindInt(3, static_cast<std::int64_t>(documentId))
					&& stmt.stepDone();
			});
		}

		const std::lock_guard cacheLock(s.cacheMutex);
		changed = (s.favorites.erase(
			FavoriteKey{ accountId, kindInt, documentId }) > 0);
	}

	if (changed) {
		s.localFavoritesChangedStream.fire({});
	}
}

std::vector<LocalFavoriteEntry> MediaRadar::localFavorites(
		AccountId accountId,
		LocalFavoriteKind kind) {
	ensureLoaded();
	auto &s = state();
	std::vector<LocalFavoriteEntry> result;
	{
		const std::lock_guard lock(s.cacheMutex);
		result.reserve(s.favorites.size());
		for (const auto &[key, entry] : s.favorites) {
			if ((accountId == 0 || entry.accountId == accountId)
				&& entry.kind == kind) {
				result.push_back(entry);
			}
		}
	}
	std::sort(result.begin(), result.end(), [](const auto &a, const auto &b) {
		if (a.addedAt != b.addedAt) {
			return a.addedAt > b.addedAt;
		}
		return a.documentId > b.documentId;
	});
	return result;
}

rpl::producer<> MediaRadar::localFavoritesChanged() {
	return state().localFavoritesChangedStream.events();
}

// ---------------------------------------------------------------------------
// #34 Mention & Keyword Radar Unified Feed
// ---------------------------------------------------------------------------

bool MediaRadar::radarEnabled() {
	auto &s = state();
	const auto cached = s.radarEnabledCache.load(std::memory_order_acquire);
	if (cached >= 0) {
		return cached != 0;
	}
	const auto value = readSetting<bool>(
		QString::fromUtf8(kKeyRadarEnabled),
		true);
	s.radarEnabledCache.store(value ? 1 : 0, std::memory_order_release);
	return value;
}

void MediaRadar::setRadarEnabled(bool value) {
	state().radarEnabledCache.store(value ? 1 : 0, std::memory_order_release);
	writeSetting<bool>(QString::fromUtf8(kKeyRadarEnabled), value);
	state().radarChangedStream.fire({});
}

bool MediaRadar::radarTrackMentions() {
	auto &s = state();
	const auto cached = s.radarTrackMentionsCache.load(std::memory_order_acquire);
	if (cached >= 0) {
		return cached != 0;
	}
	const auto value = readSetting<bool>(
		QString::fromUtf8(kKeyRadarTrackMentions),
		true);
	s.radarTrackMentionsCache.store(value ? 1 : 0, std::memory_order_release);
	return value;
}

void MediaRadar::setRadarTrackMentions(bool value) {
	state().radarTrackMentionsCache.store(value ? 1 : 0, std::memory_order_release);
	writeSetting<bool>(QString::fromUtf8(kKeyRadarTrackMentions), value);
	state().radarChangedStream.fire({});
}

bool MediaRadar::radarToastEnabled() {
	auto &s = state();
	const auto cached = s.radarToastEnabledCache.load(std::memory_order_acquire);
	if (cached >= 0) {
		return cached != 0;
	}
	const auto value = readSetting<bool>(
		QString::fromUtf8(kKeyRadarToastEnabled),
		true);
	s.radarToastEnabledCache.store(value ? 1 : 0, std::memory_order_release);
	return value;
}

void MediaRadar::setRadarToastEnabled(bool value) {
	state().radarToastEnabledCache.store(value ? 1 : 0, std::memory_order_release);
	writeSetting<bool>(QString::fromUtf8(kKeyRadarToastEnabled), value);
	state().radarChangedStream.fire({});
}

std::vector<RadarRule> MediaRadar::radarRules() {
	ensureLoaded();
	auto &s = state();
	const std::lock_guard lock(s.cacheMutex);
	std::vector<RadarRule> result;
	result.reserve(s.rules.size());
	for (const auto &item : s.rules) {
		result.push_back(item.rule);
	}
	return result;
}

bool MediaRadar::addRadarRule(
		const QString &pattern,
		bool isRegex,
		QString *errorOut) {
	if (pattern.trimmed().isEmpty()) {
		if (errorOut) {
			*errorOut = QStringLiteral("Pattern cannot be empty.");
		}
		return false;
	}
	QRegularExpression compiled;
	if (isRegex) {
		compiled = compileRadarRegex(pattern);
		if (!compiled.isValid()) {
			if (errorOut) {
				*errorOut = compiled.errorString();
			}
			return false;
		}
	}

	ensureLoaded();
	auto &s = state();
	{
		const std::lock_guard opLock(s.opMutex);
		{
			const std::lock_guard cacheLock(s.cacheMutex);
			for (const auto &existing : s.rules) {
				if (existing.rule.pattern == pattern) {
					if (errorOut) {
						*errorOut = QStringLiteral("Radar rule already exists.");
					}
					return false;
				}
			}
		}

		std::int64_t newId = 0;
		if (Database::instance().isOpen()) {
			const auto inserted = Database::instance().withHandle<std::int64_t>(
				[&](sqlite3 *db) -> std::int64_t {
					if (!db || !ensureTables(db)) {
						return 0;
					}
					Statement stmt(db,
						"INSERT INTO spark_radar_rules(pattern, is_regex, enabled) "
						"VALUES(?,?,1);");
					if (!stmt.ok()
						|| !stmt.bindText(1, pattern)
						|| !stmt.bindBool(2, isRegex)
						|| !stmt.stepDone()) {
						return 0;
					}
					return static_cast<std::int64_t>(sqlite3_last_insert_rowid(db));
				});
			if (inserted == 0) {
				if (errorOut) {
					*errorOut = QStringLiteral("Failed to save radar rule.");
				}
				return false;
			}
			newId = inserted;
		}

		{
			const std::lock_guard cacheLock(s.cacheMutex);
			if (newId == 0) {
				newId = nextFallbackIdLocked(s);
			}
			CompiledRadarRule item;
			item.rule.id = newId;
			item.rule.pattern = pattern;
			item.rule.isRegex = isRegex;
			item.rule.enabled = true;
			item.regex = std::move(compiled);
			s.rules.push_back(std::move(item));
		}
	}

	s.radarChangedStream.fire({});
	return true;
}

void MediaRadar::removeRadarRule(std::int64_t id) {
	ensureLoaded();
	auto &s = state();
	auto changed = false;
	{
		const std::lock_guard opLock(s.opMutex);
		if (id > 0 && Database::instance().isOpen()) {
			(void)Database::instance().withHandle<bool>([&](sqlite3 *db) {
				if (!db || !ensureTables(db)) {
					return false;
				}
				Statement stmt(db, "DELETE FROM spark_radar_rules WHERE id = ?;");
				return stmt.ok() && stmt.bindInt(1, id) && stmt.stepDone();
			});
		}

		const std::lock_guard cacheLock(s.cacheMutex);
		const auto it = std::remove_if(
			s.rules.begin(),
			s.rules.end(),
			[id](const CompiledRadarRule &item) {
				return item.rule.id == id;
			});
		if (it != s.rules.end()) {
			s.rules.erase(it, s.rules.end());
			changed = true;
		}
	}
	if (changed) {
		s.radarChangedStream.fire({});
	}
}

void MediaRadar::setRadarRuleEnabled(std::int64_t id, bool enabled) {
	ensureLoaded();
	auto &s = state();
	auto changed = false;
	{
		const std::lock_guard opLock(s.opMutex);
		if (id > 0 && Database::instance().isOpen()) {
			(void)Database::instance().withHandle<bool>([&](sqlite3 *db) {
				if (!db || !ensureTables(db)) {
					return false;
				}
				Statement stmt(db,
					"UPDATE spark_radar_rules SET enabled = ? WHERE id = ?;");
				return stmt.ok()
					&& stmt.bindBool(1, enabled)
					&& stmt.bindInt(2, id)
					&& stmt.stepDone();
			});
		}

		const std::lock_guard cacheLock(s.cacheMutex);
		for (auto &item : s.rules) {
			if (item.rule.id == id) {
				if (item.rule.enabled != enabled) {
					item.rule.enabled = enabled;
					changed = true;
				}
				break;
			}
		}
	}
	if (changed) {
		s.radarChangedStream.fire({});
	}
}

std::optional<RadarHit> MediaRadar::checkAndRecordIncoming(
		AccountId accountId,
		PeerId peerId,
		MsgId msgId,
		const QString &peerName,
		const QString &senderName,
		const QString &text,
		bool mentionsMe,
		std::int64_t msgDate) {
	if (!radarEnabled() || !accountId || !peerId || !msgId) {
		return std::nullopt;
	}
	const auto trackMention = radarTrackMentions() && mentionsMe;
	if (!trackMention && text.isEmpty()) {
		return std::nullopt;
	}

	ensureLoaded();
	auto &s = state();
	std::optional<RadarHit> recorded;

	{
		const std::lock_guard cacheLock(s.cacheMutex);
		const PeerMsgKey key{ accountId, peerId, msgId };
		if (s.hitKeys.find(key) != s.hitKeys.end()) {
			return std::nullopt;
		}

		QString matchedRule;
		if (trackMention) {
			matchedRule = QStringLiteral("@mention");
		} else {
			for (const auto &entry : s.rules) {
				if (!entry.rule.enabled || entry.rule.pattern.isEmpty()) {
					continue;
				}
				if (entry.rule.isRegex) {
					if (entry.regex.isValid() && entry.regex.match(text).hasMatch()) {
						matchedRule = entry.rule.pattern;
						break;
					}
				} else {
					if (text.contains(entry.rule.pattern, Qt::CaseInsensitive)) {
						matchedRule = entry.rule.pattern;
						break;
					}
				}
			}
		}

		if (matchedRule.isEmpty()) {
			return std::nullopt;
		}

		RadarHit hit;
		hit.id = nextFallbackIdLocked(s);
		hit.accountId = accountId;
		hit.peerId = peerId;
		hit.msgId = msgId;
		hit.peerName = peerName;
		hit.senderName = senderName;
		hit.matchedRule = std::move(matchedRule);
		hit.messageText = text;
		hit.msgDate = msgDate;

		pushHitToRingLocked(s, hit);
		recorded = std::move(hit);
	}

	if (Database::instance().isOpen()) {
		const auto hitCopy = *recorded;
		s.asyncWriter.post([hitCopy]() {
			if (!Database::instance().isOpen()) {
				return;
			}
			auto &st = state();
			const std::lock_guard opLock(st.opMutex);
			if (!Database::instance().isOpen()) {
				return;
			}
			(void)Database::instance().withHandle<bool>([&](sqlite3 *db) {
				if (!db || !ensureTables(db)) {
					return false;
				}
				Statement stmt(db,
					"INSERT OR IGNORE INTO spark_radar_hits("
					"account_id, peer_id, msg_id, peer_name, sender_name, "
					"matched_rule, message_text, msg_date) "
					"VALUES(?,?,?,?,?,?,?,?);");
				return stmt.ok()
					&& stmt.bindInt(1, static_cast<std::int64_t>(hitCopy.accountId))
					&& stmt.bindInt(2, static_cast<std::int64_t>(hitCopy.peerId))
					&& stmt.bindInt(3, static_cast<std::int64_t>(hitCopy.msgId))
					&& stmt.bindText(4, hitCopy.peerName)
					&& stmt.bindText(5, hitCopy.senderName)
					&& stmt.bindText(6, hitCopy.matchedRule)
					&& stmt.bindText(7, hitCopy.messageText)
					&& stmt.bindInt(8, hitCopy.msgDate)
					&& stmt.stepDone();
			});
		});
	}

	s.radarHitRecordedStream.fire_copy(*recorded);
	s.radarChangedStream.fire({});
	return recorded;
}

std::vector<RadarHit> MediaRadar::radarHits(
		AccountId accountId,
		const QString &searchQuery,
		int limit) {
	ensureLoaded();
	auto &s = state();
	const auto needle = searchQuery.trimmed();
	const auto maxCount = (limit > 0)
		? static_cast<std::size_t>(limit)
		: kMaxRadarHitsRing;

	std::vector<RadarHit> result;
	{
		const std::lock_guard lock(s.cacheMutex);
		result.reserve((std::min)(s.hits.size(), maxCount));
		for (const auto &hit : s.hits) {
			if (accountId != 0 && hit.accountId != accountId) {
				continue;
			}
			if (!matchesQuery(hit, needle)) {
				continue;
			}
			result.push_back(hit);
			if (result.size() >= maxCount) {
				break;
			}
		}
	}
	return result;
}

void MediaRadar::clearRadarHits(AccountId accountId) {
	ensureLoaded();
	auto &s = state();
	s.asyncWriter.drain();
	auto changed = false;

	{
		const std::lock_guard opLock(s.opMutex);
		if (Database::instance().isOpen()) {
			(void)Database::instance().withHandle<bool>([&](sqlite3 *db) {
				if (!db || !ensureTables(db)) {
					return false;
				}
				if (accountId == 0) {
					return Database::exec(db, "DELETE FROM spark_radar_hits;");
				}
				Statement stmt(db,
					"DELETE FROM spark_radar_hits WHERE account_id = ?;");
				return stmt.ok()
					&& stmt.bindInt(1, static_cast<std::int64_t>(accountId))
					&& stmt.stepDone();
			});
		}

		const std::lock_guard cacheLock(s.cacheMutex);
		if (accountId == 0) {
			changed = !s.hits.empty();
			s.hits.clear();
			s.hitKeys.clear();
		} else {
			std::deque<RadarHit> remaining;
			for (auto &hit : s.hits) {
				if (hit.accountId == accountId) {
					s.hitKeys.erase(PeerMsgKey{
						hit.accountId,
						hit.peerId,
						hit.msgId,
					});
					changed = true;
				} else {
					remaining.push_back(std::move(hit));
				}
			}
			s.hits = std::move(remaining);
		}
	}

	if (changed) {
		s.radarChangedStream.fire({});
	}
}

rpl::producer<RadarHit> MediaRadar::radarHitRecorded() {
	return state().radarHitRecordedStream.events();
}

rpl::producer<> MediaRadar::radarChanged() {
	return state().radarChangedStream.events();
}

} // namespace Spark
