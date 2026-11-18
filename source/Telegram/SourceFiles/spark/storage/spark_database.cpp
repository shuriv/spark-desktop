#include "spark/storage/spark_database.h"

#include "spark/spark_host.h"
#include "spark/spark_settings.h"
#include "spark/storage/spark_archive_crypto.h"

#include <sqlite3.h>

#include <QtCore/QDir>
#include <QtCore/QFileInfo>
#include <QtCore/QString>
#include <QtCore/QtGlobal>

#include <algorithm>
#include <iterator>
#include <limits>
#include <mutex>
#include <utility>

#if defined(SPARK_HAS_SQLITE_VEC) && (SPARK_HAS_SQLITE_VEC != 0)
extern "C" {
struct sqlite3_api_routines;
int sqlite3_vec_init(
	sqlite3 *db,
	char **pzErrMsg,
	const sqlite3_api_routines *pApi);
}
#endif

namespace Spark {
namespace {

std::mutex ReadStateMutex;
std::unordered_map<PeerTopicKey, ReadState> ReadStates;

constexpr std::string_view kInsertDeleted = R"sql(
INSERT INTO spark_deleted_messages(
    account_id, peer_id, topic_root_id, msg_id, sender_id, msg_date,
    deleted_at, is_ttl_expired, text_plain, entities_json,
    reply_to_msg_id, media_path, media_meta_json)
VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?)
ON CONFLICT(account_id, peer_id, msg_id) DO UPDATE SET
    topic_root_id = excluded.topic_root_id,
    deleted_at = excluded.deleted_at,
    is_ttl_expired = excluded.is_ttl_expired,
    text_plain = excluded.text_plain,
    entities_json = excluded.entities_json,
    media_path = excluded.media_path,
    media_meta_json = excluded.media_meta_json;
)sql";

constexpr std::string_view kInsertRevision = R"sql(
INSERT INTO spark_edited_revisions(
    account_id, peer_id, msg_id, edit_date, old_text,
    old_entities_json, old_media_path)
VALUES(?,?,?,?,?,?,?);
)sql";

constexpr std::string_view kUpsertReadState = R"sql(
INSERT INTO spark_read_state(
    account_id, peer_id, topic_root_id,
    local_read_inbox_max_id, server_read_inbox_max_id)
VALUES(?,?,?,?,?)
ON CONFLICT(account_id, peer_id, topic_root_id) DO UPDATE SET
    local_read_inbox_max_id = MAX(
        spark_read_state.local_read_inbox_max_id,
        excluded.local_read_inbox_max_id),
    server_read_inbox_max_id = MAX(
        spark_read_state.server_read_inbox_max_id,
        excluded.server_read_inbox_max_id);
)sql";

constexpr std::string_view kUpsertStoryRead = R"sql(
INSERT INTO spark_story_reads(account_id, peer_id, max_story_id)
VALUES(?,?,?)
ON CONFLICT(account_id, peer_id) DO UPDATE SET
    max_story_id = MAX(spark_story_reads.max_story_id, excluded.max_story_id);
)sql";

constexpr std::string_view kUpsertMessageIndex = R"sql(
INSERT INTO spark_msg_index(
    account_id, peer_id, topic_root_id, msg_id, text_plain)
VALUES(?,?,?,?,?)
ON CONFLICT(account_id, peer_id, msg_id) DO UPDATE SET
    topic_root_id = excluded.topic_root_id,
    text_plain = excluded.text_plain;
)sql";

constexpr std::string_view kSelectMessageRowId = R"sql(
SELECT msg_rowid FROM spark_msg_index
WHERE account_id = ? AND peer_id = ? AND msg_id = ?;
)sql";

constexpr std::string_view kDeleteFtsRow = R"sql(
DELETE FROM spark_msg_fts WHERE rowid = ?;
)sql";

constexpr std::string_view kInsertFts = R"sql(
INSERT INTO spark_msg_fts(rowid, text_plain, peer_id, msg_id)
VALUES(?,?,?,?);
)sql";

constexpr std::string_view kDeleteVecRow = R"sql(
DELETE FROM spark_msg_vec_accounts WHERE msg_rowid = ?1;
)sql";

constexpr std::string_view kInsertVec = R"sql(
INSERT INTO spark_msg_vec_accounts(msg_rowid, account_id, peer_id, embedding)
VALUES(?1, ?2, ?3, vec_int8(?4));
)sql";

constexpr std::string_view kDeleteVecRowLegacy = R"sql(
DELETE FROM spark_msg_vec_accounts WHERE rowid = ?1;
)sql";

constexpr std::string_view kInsertVecLegacy = R"sql(
INSERT INTO spark_msg_vec_accounts(rowid, account_id, embedding)
VALUES(?1, ?2, vec_int8(?3));
)sql";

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
		return sqlite3_bind_int64(_stmt, index,
			static_cast<sqlite3_int64>(value)) == SQLITE_OK;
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

	[[nodiscard]] bool bindText(int index, const QByteArray &value) {
		return sqlite3_bind_text(
			_stmt,
			index,
			value.constData(),
			value.size(),
			SQLITE_TRANSIENT) == SQLITE_OK;
	}

	[[nodiscard]] bool bindBlob(int index, const void *data, int size) {
		return sqlite3_bind_blob(
			_stmt, index, data, size, SQLITE_TRANSIENT) == SQLITE_OK;
	}

	[[nodiscard]] bool bindNull(int index) {
		return sqlite3_bind_null(_stmt, index) == SQLITE_OK;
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

	[[nodiscard]] QByteArray columnBytes(int index) const {
		const auto *data = static_cast<const char *>(
			sqlite3_column_blob(_stmt, index));
		const auto size = sqlite3_column_bytes(_stmt, index);
		return (data && size > 0) ? QByteArray(data, size) : QByteArray();
	}

private:
	sqlite3_stmt *_stmt = nullptr;
	bool _ok = false;
};

[[nodiscard]] const char *SqliteErrorText(sqlite3 *db) {
	return db ? sqlite3_errmsg(db) : "the database is not open";
}

[[nodiscard]] bool RunScript(sqlite3 *db, std::string_view sql) {
	if (!db) {
		return false;
	}
	char *error = nullptr;
	const auto rc = sqlite3_exec(db, sql.data(), nullptr, nullptr, &error);
	const auto ok = (rc == SQLITE_OK);
	if (!ok) {
		qWarning("Spark: SQL statement failed: %s",
			error ? error : SqliteErrorText(db));
	}
	if (error) {
		sqlite3_free(error);
	}
	return ok;
}

} // namespace

// ---------------------------------------------------------------------------
// MemorySnapshotCache
// ---------------------------------------------------------------------------

MemorySnapshotCache &MemorySnapshotCache::instance() {
	static MemorySnapshotCache cache;
	return cache;
}

void MemorySnapshotCache::setLimits(Limits limits) {
	const std::lock_guard lock(_mutex);
	_limits = limits;
}

MemorySnapshotCache::Limits MemorySnapshotCache::limits() const {
	const std::lock_guard lock(_mutex);
	return _limits;
}

void MemorySnapshotCache::dropLocked(Iterator it) {
	const PeerMsgKey key{
		it->snapshot.accountId,
		it->peerId,
		it->msgId,
	};
	const PeerKey peerKey{ it->snapshot.accountId, it->peerId };
	_bytes -= (std::min)(_bytes, it->snapshot.memoryFootprint());
	_index.erase(key);
	auto countIt = _perPeerCount.find(peerKey);
	if (countIt != _perPeerCount.end() && --countIt->second == 0) {
		_perPeerCount.erase(countIt);
	}
	_lru.erase(it);
	++_evictions;
}

MemorySnapshotCache::Iterator
MemorySnapshotCache::evictionCandidateLocked() {
	// Walk from the oldest (back) towards the front, skipping pinned deletion
	// candidates. If everything is pinned, the oldest pinned entry still goes.
	auto candidate = std::prev(_lru.end());
	for (auto it = candidate; !it->pinned; --it) {
		candidate = it;
		if (it == _lru.begin()) {
			break;
		}
	}
	return candidate;
}

void MemorySnapshotCache::evictOldestInPeerLocked(
		AccountId accountId,
		PeerId peerId) {
	for (auto it = std::prev(_lru.end()); ; --it) {
		if (it->snapshot.accountId == accountId && it->peerId == peerId) {
			dropLocked(it);
			return;
		}
		if (it == _lru.begin()) {
			return;
		}
	}
}

void MemorySnapshotCache::put(MessageSnapshot snapshot) {
	if (!snapshot.valid()) {
		return;
	}
	const std::lock_guard lock(_mutex);
	const PeerMsgKey key{ snapshot.accountId, snapshot.peerId, snapshot.msgId };
	const PeerKey peerKey{ snapshot.accountId, snapshot.peerId };
	if (const auto found = _index.find(key); found != _index.end()) {
		dropLocked(found->second);
	}
	_lru.push_front(Entry{
		std::move(snapshot),
		key.peerId,
		key.msgId,
		false,
	});
	_index[key] = _lru.begin();
	_bytes += _lru.front().snapshot.memoryFootprint();
	++_perPeerCount[peerKey];

	while (!_lru.empty()) {
		const auto count = _perPeerCount[peerKey];
		if (count <= _limits.perPeer) {
			break;
		}
		evictOldestInPeerLocked(key.accountId, key.peerId);
	}
	while (!_lru.empty() && _bytes > _limits.globalBytes) {
		dropLocked(evictionCandidateLocked());
	}
}

std::optional<MessageSnapshot> MemorySnapshotCache::find(
		AccountId accountId,
		PeerId peerId,
		MsgId msgId) const {
	const std::lock_guard lock(_mutex);
	const auto found = _index.find(PeerMsgKey{ accountId, peerId, msgId });
	if (found == _index.end()) {
		return std::nullopt;
	}
	_lru.splice(_lru.begin(), _lru, found->second);
	return found->second->snapshot;
}

std::optional<MessageSnapshot> MemorySnapshotCache::take(
		AccountId accountId,
		PeerId peerId,
		MsgId msgId) {
	const std::lock_guard lock(_mutex);
	const auto found = _index.find(PeerMsgKey{ accountId, peerId, msgId });
	if (found == _index.end()) {
		return std::nullopt;
	}
	auto result = found->second->snapshot;
	dropLocked(found->second);
	return result;
}

void MemorySnapshotCache::pin(
		AccountId accountId,
		PeerId peerId,
		MsgId msgId) {
	const std::lock_guard lock(_mutex);
	const auto found = _index.find(PeerMsgKey{ accountId, peerId, msgId });
	if (found != _index.end()) {
		found->second->pinned = true;
	}
}

void MemorySnapshotCache::erase(
		AccountId accountId,
		PeerId peerId,
		MsgId msgId) {
	const std::lock_guard lock(_mutex);
	const auto found = _index.find(PeerMsgKey{ accountId, peerId, msgId });
	if (found != _index.end()) {
		dropLocked(found->second);
	}
}

void MemorySnapshotCache::erasePeer(AccountId accountId, PeerId peerId) {
	const std::lock_guard lock(_mutex);
	for (auto it = _lru.begin(); it != _lru.end();) {
		if (it->snapshot.accountId == accountId && it->peerId == peerId) {
			dropLocked(it++);
		} else {
			++it;
		}
	}
}

void MemorySnapshotCache::clear() {
	const std::lock_guard lock(_mutex);
	_lru.clear();
	_index.clear();
	_perPeerCount.clear();
	_bytes = 0;
	_evictions = 0;
}

MemorySnapshotCache::Stats MemorySnapshotCache::stats() const {
	const std::lock_guard lock(_mutex);
	return Stats{
		_lru.size(),
		_bytes,
		_perPeerCount.size(),
		_evictions,
	};
}

// ---------------------------------------------------------------------------
// Database
// ---------------------------------------------------------------------------

void Database::DbDeleter::operator()(sqlite3 *db) const noexcept {
	if (db) {
		sqlite3_close_v2(db);
	}
}

Database::Database() {
#if defined(SPARK_HAS_SQLITE_VEC) && (SPARK_HAS_SQLITE_VEC != 0)
	static std::once_flag once;
	std::call_once(once, [] {
		sqlite3_auto_extension(
			reinterpret_cast<void (*)(void)>(&sqlite3_vec_init));
	});
#endif
}

Database::~Database() {
	close();
	_writer.stop();
}

Database &Database::instance() {
	static Database database;
	return database;
}

bool Database::execScript(sqlite3 *db, std::string_view sql) {
	return RunScript(db, sql);
}

bool Database::exec(sqlite3 *db, std::string_view sql) {
	return RunScript(db, sql);
}

bool Database::beginImmediate(sqlite3 *db) {
	return RunScript(db, "BEGIN IMMEDIATE;");
}

bool Database::commit(sqlite3 *db) {
	return RunScript(db, "COMMIT;");
}

bool Database::rollback(sqlite3 *db) {
	return RunScript(db, "ROLLBACK;");
}

bool Database::open(const QString &path) {
	return withHandle<bool>([this, path](sqlite3 *) -> bool {
		if (_open.load(std::memory_order_acquire)) {
			return true;
		}
		const QFileInfo fileInfo(path);
		const auto existedBeforeOpen = fileInfo.exists()
			&& (fileInfo.size() > 0);
		QDir().mkpath(fileInfo.absolutePath());
		const auto utf8 = path.toUtf8();
		sqlite3 *raw = nullptr;
		const auto rc = sqlite3_open_v2(
			utf8.constData(),
			&raw,
			SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX,
			nullptr);
		if (rc != SQLITE_OK || !raw) {
			qWarning("Spark: cannot open %s: %s",
				qUtf8Printable(path),
				raw ? sqlite3_errmsg(raw) : sqlite3_errstr(rc));
			if (raw) {
				sqlite3_close_v2(raw);
			}
			return false;
		}
		_db.reset(raw);
		auto *db = _db.get();

		if (SparkSettings::encryptedArchive()) {
			if (!ArchiveCrypto::applyDatabaseKey(db)) {
				auto openedPlaintext = false;
				if (existedBeforeOpen) {
					_db.reset();
					db = nullptr;
					sqlite3 *plainRaw = nullptr;
					const auto plainRc = sqlite3_open_v2(
						utf8.constData(),
						&plainRaw,
						SQLITE_OPEN_READWRITE | SQLITE_OPEN_FULLMUTEX,
						nullptr);
					if (plainRc == SQLITE_OK && plainRaw) {
						_db.reset(plainRaw);
						db = _db.get();
						Statement probe(
							db,
							"SELECT count(*) FROM sqlite_master;");
						if (probe.ok() && probe.stepRow()) {
							openedPlaintext = true;
							qWarning("Spark: archive key could not be applied, "
								"but existing %s is valid plaintext SQLite; "
								"keeping it open unencrypted",
								qUtf8Printable(path));
						}
					} else if (plainRaw) {
						sqlite3_close_v2(plainRaw);
					}
				}
				if (!openedPlaintext) {
					qWarning("Spark: archive key could not be applied; refusing to "
						"open the database unkeyed");
					_db.reset();
					return false;
				}
			}
		}
		if (!RunScript(db, Schema::kPragmas)
			|| !RunScript(db, Schema::kCoreTables)
			|| !RunScript(db, Schema::kLexicalTables)) {
			qWarning("Spark: storage schema could not be created; "
				"keeping the archive closed");
			_db.reset();
			return false;
		}
#if defined(SPARK_HAS_SQLITE_VEC) && (SPARK_HAS_SQLITE_VEC != 0)
		if (!RunScript(db, Schema::kVectorTables)) {
			qWarning("Spark: sqlite-vec schema could not be created; "
				"keeping the archive closed");
			_db.reset();
			return false;
		}
#endif
		Statement readStates(db, "SELECT account_id, peer_id, topic_root_id, local_read_inbox_max_id, server_read_inbox_max_id FROM spark_read_state;");
		if (!readStates.ok()) {
			_db.reset();
			return false;
		}
		while (readStates.stepRow()) {
			const auto value = ReadState{ readStates.columnInt(0), readStates.columnInt(1),
				readStates.columnInt(2), readStates.columnInt(3), readStates.columnInt(4) };
			const auto lock = std::lock_guard(ReadStateMutex);
			auto &cached = ReadStates[PeerTopicKey{value.accountId, value.peerId, value.topicRootId}];
			cached.accountId = value.accountId;
			cached.peerId = value.peerId;
			cached.topicRootId = value.topicRootId;
			cached.localReadInboxMaxId = (std::max)(cached.localReadInboxMaxId, value.localReadInboxMaxId);
			cached.serverReadInboxMaxId = (std::max)(cached.serverReadInboxMaxId, value.serverReadInboxMaxId);
		}
		_path = path;
		_open.store(true, std::memory_order_release);
		return true;
	});
}

void Database::close() {
	withHandle<void>([this](sqlite3 *) {
		_db.reset();
		_open.store(false, std::memory_order_release);
		ArchiveCrypto::clearDatabaseKey();
	});
}

bool Database::isOpen() const {
	return _open.load(std::memory_order_acquire);
}

sqlite3 *Database::rawHandle() const {
	return _db.get();
}

QString Database::path() const {
	return _path;
}

void Database::drain() {
	_writer.drain();
}

// ---------------------------------------------------------------------------
// StorageQueue
// ---------------------------------------------------------------------------

StorageQueue &StorageQueue::instance() {
	static StorageQueue queue;
	return queue;
}

StorageQueue::~StorageQueue() {
	stop();
}

bool StorageQueue::bindDeleted(sqlite3 *db, const DeletedRecord &record) {
	Statement statement(db, kInsertDeleted);
	const auto &s = record.snapshot;
	if (!statement.ok()
		|| !statement.bindInt(1, s.accountId)
		|| !statement.bindInt(2, s.peerId)
		|| !statement.bindInt(3, s.topicRootId)
		|| !statement.bindInt(4, s.msgId)
		|| !statement.bindInt(5, s.senderId)
		|| !statement.bindInt(6, s.date)
		|| !statement.bindInt(7, record.deletedAt)
		|| !statement.bindInt(8, record.isTtlExpired ? 1 : 0)
		|| !statement.bindText(9, s.textPlain)
		|| !statement.bindText(10, s.entitiesJson)
		|| !statement.bindInt(11, s.replyToMsgId)) {
		return false;
	}
	if (s.mediaPath.isEmpty()) {
		if (!statement.bindNull(12) || !statement.bindText(13, QByteArray())) {
			return false;
		}
	} else if (!statement.bindText(12, s.mediaPath)
		|| !statement.bindText(13, s.mediaMetaJson)) {
		return false;
	}
	return statement.stepDone();
}

bool StorageQueue::bindRevision(
		sqlite3 *db,
		const EditedRevision &revision) {
	Statement statement(db, kInsertRevision);
	return statement.ok()
		&& statement.bindInt(1, revision.accountId)
		&& statement.bindInt(2, revision.peerId)
		&& statement.bindInt(3, revision.msgId)
		&& statement.bindInt(4, revision.editDate)
		&& statement.bindText(5, revision.oldText)
		&& statement.bindText(6, revision.oldEntitiesJson)
		&& (revision.oldMediaPath.isEmpty()
			? statement.bindNull(7)
			: statement.bindText(7, revision.oldMediaPath))
		&& statement.stepDone();
}

bool StorageQueue::bindReadState(sqlite3 *db, const ReadState &state) {
	Statement statement(db, kUpsertReadState);
	return statement.ok()
		&& statement.bindInt(1, state.accountId)
		&& statement.bindInt(2, state.peerId)
		&& statement.bindInt(3, state.topicRootId)
		&& statement.bindInt(4, state.localReadInboxMaxId)
		&& statement.bindInt(5, state.serverReadInboxMaxId)
		&& statement.stepDone();
}

bool StorageQueue::bindStoryRead(sqlite3 *db, const StoryRead &read) {
	Statement statement(db, kUpsertStoryRead);
	return statement.ok()
		&& statement.bindInt(1, read.accountId)
		&& statement.bindInt(2, read.peerId)
		&& statement.bindInt(3, read.maxStoryId)
		&& statement.stepDone();
}

bool StorageQueue::bindMessageIndex(
		sqlite3 *db,
		FtsRecord &record,
		TopicRootId topicRootId,
		std::int64_t &rowId) {
	const auto accountId = record.accountId;
	if (!accountId || !record.peerId || !record.msgId) {
		return false;
	}
	{
		Statement statement(db, kUpsertMessageIndex);
		if (!statement.ok()
			|| !statement.bindInt(1, accountId)
			|| !statement.bindInt(2, record.peerId)
			|| !statement.bindInt(3, topicRootId)
			|| !statement.bindInt(4, record.msgId)
			|| !statement.bindText(5, record.textPlain)
			|| !statement.stepDone()) {
			return false;
		}
	}
	Statement lookup(db, kSelectMessageRowId);
	if (!lookup.ok()
		|| !lookup.bindInt(1, accountId)
		|| !lookup.bindInt(2, record.peerId)
		|| !lookup.bindInt(3, record.msgId)
		|| !lookup.stepRow()) {
		return false;
	}
	rowId = lookup.columnInt(0);
	record.msgRowId = rowId;
	return rowId != 0;
}

bool StorageQueue::bindFts(sqlite3 *db, const FtsRecord &record) {
	Statement owner(db, "SELECT 1 FROM spark_msg_index WHERE msg_rowid = ? "
		"AND account_id = ? AND peer_id = ? AND msg_id = ?;");
	if (!record.accountId
		|| !owner.ok()
		|| !owner.bindInt(1, record.msgRowId)
		|| !owner.bindInt(2, record.accountId)
		|| !owner.bindInt(3, record.peerId)
		|| !owner.bindInt(4, record.msgId)
		|| !owner.stepRow()) {
		return false;
	}
	{
		Statement remove(db, kDeleteFtsRow);
		if (!remove.ok()
			|| !remove.bindInt(1, record.msgRowId)
			|| !remove.stepDone()) {
			return false;
		}
	}
	Statement statement(db, kInsertFts);
	return statement.ok()
		&& statement.bindInt(1, record.msgRowId)
		&& statement.bindText(2, record.textPlain)
		&& statement.bindInt(3, record.peerId)
		&& statement.bindInt(4, record.msgId)
		&& statement.stepDone();
}

bool StorageQueue::bindEmbedding(
		sqlite3 *db,
		const EmbeddingRecord &record) {
	Statement owner(db, "SELECT 1 FROM spark_msg_index WHERE msg_rowid = ? "
		"AND account_id = ? AND peer_id = ?;");
	if (!record.valid()
		|| !owner.ok()
		|| !owner.bindInt(1, record.msgRowId)
		|| !owner.bindInt(2, record.accountId)
		|| !owner.bindInt(3, record.peerId)
		|| !owner.stepRow()) {
		return false;
	}
	Statement statement(db, kInsertVec);
	if (statement.ok()) {
		Statement remove(db, kDeleteVecRow);
		if (!remove.ok()
			|| !remove.bindInt(1, record.msgRowId)
			|| !remove.stepDone()) {
			return false;
		}
		return statement.bindInt(1, record.msgRowId)
			&& statement.bindInt(2, record.accountId)
			&& statement.bindInt(3, record.peerId)
			&& statement.bindBlob(
				4,
				record.embedding.data(),
				static_cast<int>(record.embedding.size()))
			&& statement.stepDone();
	}
	Statement removeLegacy(db, kDeleteVecRowLegacy);
	if (!removeLegacy.ok()
		|| !removeLegacy.bindInt(1, record.msgRowId)
		|| !removeLegacy.stepDone()) {
		return false;
	}
	Statement legacy(db, kInsertVecLegacy);
	return legacy.ok()
		&& legacy.bindInt(1, record.msgRowId)
		&& legacy.bindInt(2, record.accountId)
		&& legacy.bindBlob(
			3,
			record.embedding.data(),
			static_cast<int>(record.embedding.size()))
		&& legacy.stepDone();
}

bool StorageQueue::writeBatch(sqlite3 *db, const Batch &batch) {
	if (batch.empty()) {
		return true;
	}
	if (!db) {
		return false;
	}
	if (!Database::beginImmediate(db)) {
		return false;
	}
	auto ok = true;
	for (auto it = batch.messageIndex.begin();
		ok && it != batch.messageIndex.end();
		++it) {
		auto record = it->first;
		std::int64_t rowId = 0;
		ok = bindMessageIndex(db, record, it->second, rowId);
	}
	// Vector + FTS rows share the rowid produced by spark_msg_index.
	for (auto it = batch.fts.begin(); ok && it != batch.fts.end(); ++it) {
		auto record = *it;
		if (record.msgRowId == 0) {
			std::int64_t rowId = 0;
			ok = bindMessageIndex(db, record, record.topicRootId, rowId);
			if (!ok) {
				break;
			}
		}
		ok = bindFts(db, record);
	}
	for (auto it = batch.embeddings.begin();
		ok && it != batch.embeddings.end();
		++it) {
		if (!it->valid()) {
			continue;
		}
		if (!bindEmbedding(db, *it)) {
			qWarning("Spark: sqlite-vec insert skipped for msg_rowid=%lld: %s",
				static_cast<long long>(it->msgRowId),
				SqliteErrorText(db));
		}
	}
	for (auto it = batch.deleted.begin(); ok && it != batch.deleted.end(); ++it) {
		ok = bindDeleted(db, *it);
	}
	for (auto it = batch.revisions.begin();
		ok && it != batch.revisions.end();
		++it) {
		ok = bindRevision(db, *it);
	}
	for (auto it = batch.readStates.begin();
		ok && it != batch.readStates.end();
		++it) {
		ok = bindReadState(db, *it);
	}
	for (auto it = batch.storyReads.begin();
		ok && it != batch.storyReads.end();
		++it) {
		ok = bindStoryRead(db, *it);
	}
	if (ok && !Database::commit(db)) {
		qWarning("Spark: storage commit failed");
		ok = false;
	}
	if (!ok && !Database::rollback(db)) {
		qWarning("Spark: storage rollback failed; the writer still holds an "
			"open transaction");
	}
	return ok;
}

StorageQueue::Batch StorageQueue::takeBatch() {
	const std::lock_guard lock(_mutex);
	Batch batch;
	batch.deleted.swap(_pending.deleted);
	batch.revisions.swap(_pending.revisions);
	batch.readStates.swap(_pending.readStates);
	batch.storyReads.swap(_pending.storyReads);
	batch.embeddings.swap(_pending.embeddings);
	batch.fts.swap(_pending.fts);
	batch.messageIndex.swap(_pending.messageIndex);
	return batch;
}

bool StorageQueue::hasPending() const {
	const std::lock_guard lock(_mutex);
	return !_pending.empty();
}

void StorageQueue::prepareStart() {
	_suspended.store(false, std::memory_order_release);
	_accepting.store(true, std::memory_order_release);
}

void StorageQueue::prepareSuspend() {
	_suspended.store(true, std::memory_order_release);
	_accepting.store(false, std::memory_order_release);
	_wake.notify_all();
}

void StorageQueue::start() {
	{
		const std::lock_guard lock(_mutex);
		if (_running || _suspended.load(std::memory_order_acquire)) {
			return;
		}
		_running = true;
		_accepting.store(true, std::memory_order_release);
	}
	if (!Database::instance().open(SparkSettings::databasePath())) {
		{
			const std::lock_guard lock(_mutex);
			_running = false;
		}
		_accepting.store(false, std::memory_order_release);
	_wake.notify_all();
		qWarning("Spark: storage queue did not start; the database could not "
			"be opened");
		return;
	}
	if (_suspended.load(std::memory_order_acquire)) {
		Database::instance().close();
		const auto lock = std::lock_guard(_mutex);
		_running = false;
		return;
	}
	_mounted.store(true, std::memory_order_release);
	_wake.notify_all();
	_ticker = std::thread([this] { tickerLoop(); });
}

void StorageQueue::tickerLoop() {
	for (;;) {
		bool shouldFlush = false;
		bool stopping = false;
		{
			std::unique_lock lock(_mutex);
			_wake.wait_for(lock, kFlushInterval, [this] {
				return _flushNow || !_running;
			});
			shouldFlush = _flushNow || !_pending.empty();
			stopping = !_running;
			_flushNow = false;
		}
		if (shouldFlush) {
			flush();
		}
		if (stopping) {
			return;
		}
	}
}

void StorageQueue::flush() {
	const auto flushLock = std::lock_guard(_flushMutex);
	if (!_mounted.load(std::memory_order_acquire)) {
		return;
	}
	auto batch = takeBatch();
	if (batch.empty()) {
		return;
	}
	const auto written = Database::instance().withHandle<bool>(
		[&batch](sqlite3 *db) { return writeBatch(db, batch); });
	if (!written) {
		const auto lock = std::lock_guard(_mutex);
		const auto restore = [](auto &target, auto &source) {
			target.insert(target.begin(), std::make_move_iterator(source.begin()),
				std::make_move_iterator(source.end()));
		};
		restore(_pending.deleted, batch.deleted);
		restore(_pending.revisions, batch.revisions);
		restore(_pending.readStates, batch.readStates);
		restore(_pending.storyReads, batch.storyReads);
		restore(_pending.embeddings, batch.embeddings);
		restore(_pending.fts, batch.fts);
		restore(_pending.messageIndex, batch.messageIndex);
		qWarning("Spark: storage batch failed; pending rows retained");
	}
}

void StorageQueue::stop() {
	_suspended.store(true, std::memory_order_release);
	_accepting.store(false, std::memory_order_release);
	_wake.notify_all();
	{
		const std::lock_guard lock(_mutex);
		if (!_running) {
			return;
		}
		_running = false;
		_flushNow = true;
	}
	_wake.notify_all();
	if (_ticker.joinable()
		&& _ticker.get_id() != std::this_thread::get_id()) {
		_ticker.join();
	}
	flush();
	Database::instance().close();
}

void StorageQueue::unmount() {
	_suspended.store(true, std::memory_order_release);
	_accepting.store(false, std::memory_order_release);
	_wake.notify_all();
	flush();
	{
		const std::lock_guard lock(_mutex);
		_pending = Batch{};
		_flushNow = false;
	}
	_mounted.store(false, std::memory_order_release);
	MemorySnapshotCache::instance().clear();
	Database::instance().close();
	qInfo("Spark: archive unmounted (streamer mode)");
}

void StorageQueue::remount() {
	_suspended.store(false, std::memory_order_release);
	if (isMounted()) {
		return;
	}
	if (!Database::instance().open(SparkSettings::databasePath())) {
		qWarning("Spark: archive remount failed; storage stays unmounted");
		return;
	}
	_accepting.store(true, std::memory_order_release);
	_mounted.store(true, std::memory_order_release);
	auto startTicker = false;
	{
		const std::lock_guard lock(_mutex);
		if (!_running) {
			_running = true;
			startTicker = true;
		}
	}
	if (startTicker) {
		if (_ticker.joinable()
			&& _ticker.get_id() != std::this_thread::get_id()) {
			_ticker.join();
		}
		_ticker = std::thread([this] { tickerLoop(); });
	}
	_wake.notify_all();
	qInfo("Spark: archive remounted");
}

bool StorageQueue::isMounted() const {
	return _mounted.load(std::memory_order_acquire)
		&& _accepting.load(std::memory_order_acquire)
		&& !_suspended.load(std::memory_order_acquire);
}

bool StorageQueue::waitForMount(std::chrono::milliseconds timeout) {
	auto lock = std::unique_lock(_mutex);
	_wake.wait_for(lock, timeout, [this] {
		return _mounted.load(std::memory_order_acquire)
			|| !_accepting.load(std::memory_order_acquire);
	});
	return isMounted();
}

#define SPARK_ENQUEUE(field, value) \
	{ \
		if (!_accepting.load(std::memory_order_acquire)) { \
			return; \
		} \
		auto wake = false; \
		{ \
			const auto lock = std::lock_guard(_mutex); \
			if (!_accepting.load(std::memory_order_acquire)) { \
				return; \
			} \
			_pending.field.emplace_back(std::move(value)); \
			wake = _pending.size() >= kFlushThreshold; \
			_flushNow = _flushNow || wake; \
		} \
		if (wake) { \
			_wake.notify_all(); \
		} \
	}

void StorageQueue::enqueueDeleted(DeletedRecord record) {
	SPARK_ENQUEUE(deleted, record)
}

void StorageQueue::enqueueRevision(EditedRevision revision) {
	SPARK_ENQUEUE(revisions, revision)
}

void StorageQueue::enqueueReadState(ReadState state) {
	SPARK_ENQUEUE(readStates, state)
}

void StorageQueue::enqueueStoryRead(StoryRead read) {
	SPARK_ENQUEUE(storyReads, read)
}

void StorageQueue::enqueueEmbedding(EmbeddingRecord record) {
	SPARK_ENQUEUE(embeddings, record)
}

void StorageQueue::enqueueFts(FtsRecord record) {
	SPARK_ENQUEUE(fts, record)
}

void StorageQueue::upsertMessageIndex(
		FtsRecord record,
		TopicRootId topicRootId) {
	SPARK_ENQUEUE(messageIndex, std::make_pair(std::move(record), topicRootId))
}

#undef SPARK_ENQUEUE

// ---------------------------------------------------------------------------
// Storage facade
// ---------------------------------------------------------------------------

MsgId Storage::getLocalReadMaxId(
		AccountId accountId,
		PeerId peerId,
		TopicRootId topicRootId) {
	return readState(accountId, peerId, topicRootId).localReadInboxMaxId;
}

void Storage::setLocalReadMaxId(
		AccountId accountId,
		PeerId peerId,
		TopicRootId topicRootId,
		MsgId maxId) {
	{
		const auto lock = std::lock_guard(ReadStateMutex);
		auto &value = ReadStates[PeerTopicKey{accountId, peerId, topicRootId}];
		value.accountId = accountId;
		value.peerId = peerId;
		value.topicRootId = topicRootId;
		value.localReadInboxMaxId = (std::max)(value.localReadInboxMaxId, maxId);
	}
	StorageQueue::instance().enqueueReadState(ReadState{
		accountId,
		peerId,
		topicRootId,
		maxId,
		0,
	});
}

void Storage::setServerReadMaxId(
		AccountId accountId,
		PeerId peerId,
		TopicRootId topicRootId,
		MsgId maxId) {
	{
		const auto lock = std::lock_guard(ReadStateMutex);
		auto &value = ReadStates[PeerTopicKey{accountId, peerId, topicRootId}];
		value.accountId = accountId;
		value.peerId = peerId;
		value.topicRootId = topicRootId;
		value.serverReadInboxMaxId = (std::max)(value.serverReadInboxMaxId, maxId);
	}
	StorageQueue::instance().enqueueReadState(ReadState{
		accountId,
		peerId,
		topicRootId,
		0,
		maxId,
	});
}

ReadState Storage::readState(
		AccountId accountId,
		PeerId peerId,
		TopicRootId topicRootId) {
	const auto lock = std::lock_guard(ReadStateMutex);
	const auto found = ReadStates.find(PeerTopicKey{accountId, peerId, topicRootId});
	return (found == ReadStates.end())
		? ReadState{accountId, peerId, topicRootId, 0, 0}
		: found->second;
}

std::vector<ReadState> Storage::allReadStates(AccountId accountId) {
	if (!accountId) {
		return {};
	}
	constexpr std::string_view kQuery = R"sql(
SELECT peer_id, topic_root_id, local_read_inbox_max_id, server_read_inbox_max_id
FROM spark_read_state
WHERE account_id = ?;
)sql";
	auto fromDb = Database::instance().withHandle<std::vector<ReadState>>(
		[accountId](sqlite3 *db) {
			std::vector<ReadState> rows;
			Statement statement(db, kQuery);
			if (!statement.ok() || !statement.bindInt(1, accountId)) {
				return rows;
			}
			while (statement.stepRow()) {
				rows.push_back(ReadState{
					accountId,
					statement.columnInt(0),
					statement.columnInt(1),
					statement.columnInt(2),
					statement.columnInt(3),
				});
			}
			return rows;
		});
	std::vector<ReadState> result;
	const auto lock = std::lock_guard(ReadStateMutex);
	for (const auto &row : fromDb) {
		auto &cached = ReadStates[PeerTopicKey{
			row.accountId,
			row.peerId,
			row.topicRootId,
		}];
		cached.accountId = row.accountId;
		cached.peerId = row.peerId;
		cached.topicRootId = row.topicRootId;
		cached.localReadInboxMaxId = (std::max)(
			cached.localReadInboxMaxId,
			row.localReadInboxMaxId);
		cached.serverReadInboxMaxId = (std::max)(
			cached.serverReadInboxMaxId,
			row.serverReadInboxMaxId);
	}
	for (const auto &[key, state] : ReadStates) {
		if (key.accountId == accountId) {
			result.push_back(state);
		}
	}
	return result;
}

std::vector<StoryRead> Storage::allStoryReads(AccountId accountId) {
	if (!accountId) {
		return {};
	}
	constexpr std::string_view kQuery = R"sql(
SELECT peer_id, max_story_id
FROM spark_story_reads
WHERE account_id = ?;
)sql";
	return Database::instance().withHandle<std::vector<StoryRead>>(
		[accountId](sqlite3 *db) {
			std::vector<StoryRead> result;
			Statement statement(db, kQuery);
			if (!statement.ok() || !statement.bindInt(1, accountId)) {
				return result;
			}
			while (statement.stepRow()) {
				result.push_back(StoryRead{
					accountId,
					statement.columnInt(0),
					static_cast<StoryId>(statement.columnInt(1)),
				});
			}
			return result;
		});
}

std::optional<DeletedRecord> Storage::deletedMessage(
		AccountId accountId,
		PeerId peerId,
		MsgId msgId) {
	if (!accountId || !peerId || !msgId) {
		return std::nullopt;
	}
	constexpr std::string_view kQuery = R"sql(
SELECT id, peer_id, topic_root_id, msg_id, sender_id, msg_date, deleted_at,
       is_ttl_expired, text_plain, entities_json, reply_to_msg_id,
       media_path, media_meta_json
FROM spark_deleted_messages
WHERE account_id = ? AND peer_id = ? AND msg_id = ?
LIMIT 1;
)sql";
	return Database::instance().withHandle<std::optional<DeletedRecord>>(
		[accountId, peerId, msgId](sqlite3 *db) -> std::optional<DeletedRecord> {
			Statement statement(db, kQuery);
			if (!statement.ok()
				|| !statement.bindInt(1, accountId)
				|| !statement.bindInt(2, peerId)
				|| !statement.bindInt(3, msgId)
				|| !statement.stepRow()) {
				return std::nullopt;
			}
			DeletedRecord record;
			record.rowId = statement.columnInt(0);
			record.snapshot.accountId = accountId;
			record.snapshot.peerId = statement.columnInt(1);
			record.snapshot.topicRootId = statement.columnInt(2);
			record.snapshot.msgId = statement.columnInt(3);
			record.snapshot.senderId = statement.columnInt(4);
			record.snapshot.date = statement.columnInt(5);
			record.deletedAt = statement.columnInt(6);
			record.isTtlExpired = statement.columnInt(7) != 0;
			record.snapshot.textPlain = statement.columnString(8);
			record.snapshot.entitiesJson = statement.columnBytes(9);
			record.snapshot.replyToMsgId = statement.columnInt(10);
			record.snapshot.mediaPath = statement.columnString(11);
			record.snapshot.mediaMetaJson = statement.columnBytes(12);
			return record;
		});
}

std::vector<DeletedRecord> Storage::deletedInRange(
		AccountId accountId,
		PeerId peerId,
		TopicRootId topicRootId,
		MessageIdRange range) {
	constexpr std::string_view kQuery = R"sql(
SELECT id, peer_id, topic_root_id, msg_id, sender_id, msg_date, deleted_at,
       is_ttl_expired, text_plain, entities_json, reply_to_msg_id,
       media_path, media_meta_json
FROM spark_deleted_messages
WHERE account_id = ? AND peer_id = ? AND topic_root_id = ?
  AND msg_id BETWEEN ? AND ?
ORDER BY msg_id ASC;
)sql";
	return Database::instance().withHandle<std::vector<DeletedRecord>>(
		[accountId, peerId, topicRootId, range](sqlite3 *db) {
			std::vector<DeletedRecord> result;
			Statement statement(db, kQuery);
			if (!statement.ok()
				|| !statement.bindInt(1, accountId)
				|| !statement.bindInt(2, peerId)
				|| !statement.bindInt(3, topicRootId)
				|| !statement.bindInt(4, range.minId)
				|| !statement.bindInt(5, range.maxId)) {
				return result;
			}
			while (statement.stepRow()) {
				DeletedRecord record;
				record.rowId = statement.columnInt(0);
				record.snapshot.accountId = accountId;
				record.snapshot.peerId = statement.columnInt(1);
				record.snapshot.topicRootId = statement.columnInt(2);
				record.snapshot.msgId = statement.columnInt(3);
				record.snapshot.senderId = statement.columnInt(4);
				record.snapshot.date = statement.columnInt(5);
				record.deletedAt = statement.columnInt(6);
				record.isTtlExpired = statement.columnInt(7) != 0;
				record.snapshot.textPlain = statement.columnString(8);
				record.snapshot.entitiesJson = statement.columnBytes(9);
				record.snapshot.replyToMsgId = statement.columnInt(10);
				record.snapshot.mediaPath = statement.columnString(11);
				record.snapshot.mediaMetaJson = statement.columnBytes(12);
				result.push_back(std::move(record));
			}
			return result;
		});
}

std::vector<DeletedRecord> Storage::deletedInPeerRange(
		AccountId accountId,
		PeerId peerId,
		MessageIdRange range) {
	if (!accountId || !peerId || range.maxId < range.minId) {
		return {};
	}
	constexpr std::string_view kQuery = R"sql(
SELECT id, peer_id, topic_root_id, msg_id, sender_id, msg_date, deleted_at,
       is_ttl_expired, text_plain, entities_json, reply_to_msg_id,
       media_path, media_meta_json
FROM spark_deleted_messages
WHERE account_id = ? AND peer_id = ?
  AND msg_id BETWEEN ? AND ?
ORDER BY msg_id ASC;
)sql";
	return Database::instance().withHandle<std::vector<DeletedRecord>>(
		[accountId, peerId, range](sqlite3 *db) {
			std::vector<DeletedRecord> result;
			Statement statement(db, kQuery);
			if (!statement.ok()
				|| !statement.bindInt(1, accountId)
				|| !statement.bindInt(2, peerId)
				|| !statement.bindInt(3, range.minId)
				|| !statement.bindInt(4, range.maxId)) {
				return result;
			}
			while (statement.stepRow()) {
				DeletedRecord record;
				record.rowId = statement.columnInt(0);
				record.snapshot.accountId = accountId;
				record.snapshot.peerId = statement.columnInt(1);
				record.snapshot.topicRootId = statement.columnInt(2);
				record.snapshot.msgId = statement.columnInt(3);
				record.snapshot.senderId = statement.columnInt(4);
				record.snapshot.date = statement.columnInt(5);
				record.deletedAt = statement.columnInt(6);
				record.isTtlExpired = statement.columnInt(7) != 0;
				record.snapshot.textPlain = statement.columnString(8);
				record.snapshot.entitiesJson = statement.columnBytes(9);
				record.snapshot.replyToMsgId = statement.columnInt(10);
				record.snapshot.mediaPath = statement.columnString(11);
				record.snapshot.mediaMetaJson = statement.columnBytes(12);
				result.push_back(std::move(record));
			}
			return result;
		});
}

std::vector<DeletedRecord> Storage::allDeletedFor(
		AccountId accountId,
		PeerId peerId) {
	constexpr std::string_view kQuery = R"sql(
SELECT id, peer_id, topic_root_id, msg_id, sender_id, msg_date, deleted_at,
       is_ttl_expired, text_plain, entities_json, reply_to_msg_id,
       media_path, media_meta_json
FROM spark_deleted_messages
WHERE account_id = ? AND peer_id = ?
ORDER BY msg_id ASC;
)sql";
	return Database::instance().withHandle<std::vector<DeletedRecord>>(
		[accountId, peerId](sqlite3 *db) {
			std::vector<DeletedRecord> result;
			Statement statement(db, kQuery);
			if (!statement.ok()
				|| !statement.bindInt(1, accountId)
				|| !statement.bindInt(2, peerId)) {
				return result;
			}
			while (statement.stepRow()) {
				DeletedRecord record;
				record.rowId = statement.columnInt(0);
				record.snapshot.accountId = accountId;
				record.snapshot.peerId = statement.columnInt(1);
				record.snapshot.topicRootId = statement.columnInt(2);
				record.snapshot.msgId = statement.columnInt(3);
				record.snapshot.senderId = statement.columnInt(4);
				record.snapshot.date = statement.columnInt(5);
				record.deletedAt = statement.columnInt(6);
				record.isTtlExpired = statement.columnInt(7) != 0;
				record.snapshot.textPlain = statement.columnString(8);
				record.snapshot.entitiesJson = statement.columnBytes(9);
				record.snapshot.replyToMsgId = statement.columnInt(10);
				record.snapshot.mediaPath = statement.columnString(11);
				record.snapshot.mediaMetaJson = statement.columnBytes(12);
				result.push_back(std::move(record));
			}
			return result;
		});
}

std::vector<EditedRevision> Storage::revisionsFor(
		AccountId accountId,
		PeerId peerId,
		MsgId msgId) {
	constexpr std::string_view kQuery = R"sql(
SELECT revision_id, edit_date, old_text, old_entities_json, old_media_path
FROM spark_edited_revisions
WHERE account_id = ? AND peer_id = ? AND msg_id = ?
ORDER BY edit_date ASC, revision_id ASC;
)sql";
	return Database::instance().withHandle<std::vector<EditedRevision>>(
		[accountId, peerId, msgId](sqlite3 *db) {
			std::vector<EditedRevision> result;
			Statement statement(db, kQuery);
			if (!statement.ok()
				|| !statement.bindInt(1, accountId)
				|| !statement.bindInt(2, peerId)
				|| !statement.bindInt(3, msgId)) {
				return result;
			}
			while (statement.stepRow()) {
				EditedRevision revision;
				revision.accountId = accountId;
				revision.peerId = peerId;
				revision.msgId = msgId;
				revision.revisionId = statement.columnInt(0);
				revision.editDate = statement.columnInt(1);
				revision.oldText = statement.columnString(2);
				revision.oldEntitiesJson = statement.columnBytes(3);
				revision.oldMediaPath = statement.columnString(4);
				result.push_back(std::move(revision));
			}
			return result;
		});
}

QString Storage::pluginSetting(
		const QString &pluginId,
		const QString &key,
		const QString &fallback) {
	constexpr std::string_view kQuery = R"sql(
SELECT setting_value_json FROM spark_plugin_settings
WHERE plugin_id = ? AND setting_key = ?;
)sql";
	return Database::instance().withHandle<QString>(
		[pluginId, key, fallback](sqlite3 *db) {
			Statement statement(db, kQuery);
			if (statement.ok()
				&& statement.bindText(1, pluginId)
				&& statement.bindText(2, key)
				&& statement.stepRow()) {
				return statement.columnString(0);
			}
			return fallback;
		});
}

void Storage::setPluginSetting(
		const QString &pluginId,
		const QString &key,
		const QString &valueJson) {
	constexpr std::string_view kQuery = R"sql(
INSERT INTO spark_plugin_settings(plugin_id, setting_key, setting_value_json)
VALUES(?,?,?)
ON CONFLICT(plugin_id, setting_key) DO UPDATE SET
    setting_value_json = excluded.setting_value_json;
)sql";
	Database::instance().withHandle<void>(
		[pluginId, key, valueJson](sqlite3 *db) {
			Statement statement(db, kQuery);
			if (!statement.ok()
				|| !statement.bindText(1, pluginId)
				|| !statement.bindText(2, key)
				|| !statement.bindText(3, valueJson)
				|| !statement.stepDone()) {
				qWarning("Spark: plugin setting was not stored (%s/%s): %s",
					qUtf8Printable(pluginId),
					qUtf8Printable(key),
					SqliteErrorText(db));
			}
		});
}

QByteArray Storage::archiveMeta(const QString &key) {
	constexpr std::string_view kQuery = R"sql(
SELECT meta_value FROM spark_archive_meta WHERE meta_key = ?;
)sql";
	return Database::instance().withHandle<QByteArray>(
		[key](sqlite3 *db) {
			Statement statement(db, kQuery);
			if (statement.ok()
				&& statement.bindText(1, key)
				&& statement.stepRow()) {
				return statement.columnBytes(0);
			}
			return QByteArray();
		});
}

void Storage::setArchiveMeta(const QString &key, const QByteArray &value) {
	constexpr std::string_view kQuery = R"sql(
INSERT INTO spark_archive_meta(meta_key, meta_value) VALUES(?,?)
ON CONFLICT(meta_key) DO UPDATE SET meta_value = excluded.meta_value;
)sql";
	Database::instance().withHandle<void>(
		[key, value](sqlite3 *db) {
			Statement statement(db, kQuery);
			if (!statement.ok()
				|| !statement.bindText(1, key)
				|| !statement.bindBlob(2, value.constData(), value.size())
				|| !statement.stepDone()) {
				qWarning("Spark: archive metadata was not stored (%s): %s",
					qUtf8Printable(key),
					SqliteErrorText(db));
			}
		});
}

std::int64_t Storage::messageRowId(
		AccountId accountId,
		PeerId peerId,
		MsgId msgId) {
	return Database::instance().withHandle<std::int64_t>(
		[accountId, peerId, msgId](sqlite3 *db) {
			Statement statement(db, kSelectMessageRowId);
			if (statement.ok()
				&& statement.bindInt(1, accountId)
				&& statement.bindInt(2, peerId)
				&& statement.bindInt(3, msgId)
				&& statement.stepRow()) {
				return statement.columnInt(0);
			}
			return std::int64_t{ 0 };
		});
}

} // namespace Spark
