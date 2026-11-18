// Spark Desktop - L1 memory-first snapshot cache, coalesced WAL batch writer
// and the SQLite/SQLite-vec storage facade.
//
// Architecture (Module A.1):
//   processMessages()  -> MemorySnapshotCache::put()   [RAM only, zero disk I/O]
//   deletion event     -> MemorySnapshotCache::take()  -> StorageQueue::enqueueDeleted()
//   StorageQueue       -> BEGIN IMMEDIATE ... COMMIT    [every 500ms or 64 rows]
//
// No SQLite call is ever made from crl::on_main. All statements execute on the
// single-writer AsyncQueue owned by Database; synchronous readers post a task
// to that queue and wait on a std::promise.
#pragma once

#include "spark/spark_async.h"
#include "spark/spark_types.h"
#include "spark/storage/spark_schema.h"

#include <QtCore/QByteArray>
#include <QtCore/QString>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <future>
#include <list>
#include <memory>
#include <mutex>
#include <optional>
#include <string_view>
#include <thread>
#include <type_traits>
#include <unordered_map>
#include <vector>

struct sqlite3;

namespace Spark {

// ---------------------------------------------------------------------------
// L1: bounded, partitioned, memory-only ring buffer / LRU cache.
// ---------------------------------------------------------------------------
class MemorySnapshotCache final {
public:
	struct Limits {
		std::size_t perPeer = kMaxSnapshotsPerPeer;      // 512
		std::size_t globalBytes = kMaxSnapshotBytes;     // 32 MB
	};

	struct Stats {
		std::size_t entries = 0;
		std::size_t bytes = 0;
		std::size_t peers = 0;
		std::size_t evictions = 0;
	};

	static MemorySnapshotCache &instance();

	void setLimits(Limits limits);
	[[nodiscard]] Limits limits() const;

	// Copy a lightweight snapshot into RAM. Evicts oldest non-pinned entries
	// until both the per-peer and global ceilings are honoured.
	void put(MessageSnapshot snapshot);

	// Lookup + LRU promotion. Does not remove the entry.
	[[nodiscard]] std::optional<MessageSnapshot> find(
		AccountId accountId,
		PeerId peerId,
		MsgId msgId) const;

	// Lookup + removal, used when promoting a deleted message to SQLite.
	[[nodiscard]] std::optional<MessageSnapshot> take(
		AccountId accountId,
		PeerId peerId,
		MsgId msgId);

	// Mark an entry as a deletion candidate so it is evicted last.
	void pin(AccountId accountId, PeerId peerId, MsgId msgId);

	void erase(AccountId accountId, PeerId peerId, MsgId msgId);
	void erasePeer(AccountId accountId, PeerId peerId);
	void clear();

	[[nodiscard]] Stats stats() const;

private:
	struct Entry {
		MessageSnapshot snapshot;
		PeerId peerId = 0;
		MsgId msgId = 0;
		bool pinned = false;
	};

	using List = std::list<Entry>;
	using Iterator = List::iterator;

	[[nodiscard]] Iterator evictionCandidateLocked();
	void evictOldestInPeerLocked(AccountId accountId, PeerId peerId);
	void dropLocked(Iterator it);

	mutable std::mutex _mutex;
	Limits _limits;
	mutable List _lru; // front = most recently used
	mutable std::unordered_map<PeerMsgKey, Iterator> _index;
	std::unordered_map<PeerKey, std::size_t> _perPeerCount;
	std::size_t _bytes = 0;
	std::size_t _evictions = 0;
};

// ---------------------------------------------------------------------------
// SQLite connection owner. Exactly one writer thread; all access serialized.
// ---------------------------------------------------------------------------
class Database final {
public:
	static Database &instance();

	// Must be called through withHandle(); opening on the writer thread keeps
	// sqlite3_open_v2 / PRAGMA work off the GUI thread.
	[[nodiscard]] bool open(const QString &path);
	void close();
	[[nodiscard]] bool isOpen() const;

	// Run fn on the writer thread and return its result. If already on the
	// writer thread, fn runs inline (no deadlock, no re-post).
	template <typename T>
	[[nodiscard]] T withHandle(std::function<T(sqlite3 *)> fn) {
		if (std::this_thread::get_id() == _writer.threadId()) {
			return fn(_db.get());
		}
		auto promise = std::make_shared<std::promise<T>>();
		auto future = promise->get_future();
		_writer.post([promise, fn = std::move(fn), this]() mutable {
			try {
				if constexpr (std::is_void_v<T>) {
					fn(_db.get());
					promise->set_value();
				} else {
					promise->set_value(fn(_db.get()));
				}
			} catch (...) {
				promise->set_exception(std::current_exception());
			}
		});
		return future.get();
	}

	[[nodiscard]] sqlite3 *rawHandle() const;
	[[nodiscard]] QString path() const;
	void drain();

	// Low-level helpers, callable only from inside withHandle().
	[[nodiscard]] static bool execScript(sqlite3 *db, std::string_view sql);
	[[nodiscard]] static bool exec(sqlite3 *db, std::string_view sql);
	[[nodiscard]] static bool beginImmediate(sqlite3 *db);
	[[nodiscard]] static bool commit(sqlite3 *db);
	[[nodiscard]] static bool rollback(sqlite3 *db);

private:
	Database();
	~Database();

	struct DbDeleter {
		void operator()(sqlite3 *db) const noexcept;
	};

	AsyncQueue _writer;
	std::unique_ptr<sqlite3, DbDeleter> _db;
	QString _path;
	std::atomic<bool> _open{ false };
};

// ---------------------------------------------------------------------------
// Coalescing batch writer.
// ---------------------------------------------------------------------------
class StorageQueue final {
public:
	static StorageQueue &instance();

	static constexpr auto kFlushInterval = std::chrono::milliseconds{ 500 };
	static constexpr std::size_t kFlushThreshold = 64;

	// Opens the database on the writer thread and starts the 500ms ticker.
	void prepareStart();
	void prepareSuspend();
	void start();
	// Flush, stop the ticker and close. Called on application shutdown.
	void stop();

	void enqueueDeleted(DeletedRecord record);
	void enqueueRevision(EditedRevision revision);
	void enqueueReadState(ReadState state);
	void enqueueStoryRead(StoryRead read);
	void enqueueEmbedding(EmbeddingRecord record);
	void enqueueFts(FtsRecord record);
	void upsertMessageIndex(FtsRecord record, TopicRootId topicRootId);

	// Force a coalesced transaction now (used before queries and on shutdown).
	void flush();
	[[nodiscard]] bool hasPending() const;
	[[nodiscard]] bool acceptsWork() const {
		return _accepting.load(std::memory_order_acquire)
			&& !_suspended.load(std::memory_order_acquire);
	}

	// Streamer / Panic hotkey (Module E.4): flush, wipe every in-memory
	// artifact and close the database. Writes are dropped while unmounted.
	void unmount();
	void remount();
	[[nodiscard]] bool isMounted() const;
	[[nodiscard]] bool waitForMount(std::chrono::milliseconds timeout);

private:
	StorageQueue() = default;
	~StorageQueue();

	struct Batch {
		std::vector<DeletedRecord> deleted;
		std::vector<EditedRevision> revisions;
		std::vector<ReadState> readStates;
		std::vector<StoryRead> storyReads;
		std::vector<EmbeddingRecord> embeddings;
		std::vector<FtsRecord> fts;
		std::vector<std::pair<FtsRecord, TopicRootId>> messageIndex;

		[[nodiscard]] std::size_t size() const noexcept {
			return deleted.size() + revisions.size() + readStates.size()
				+ storyReads.size() + embeddings.size() + fts.size()
				+ messageIndex.size();
		}
		[[nodiscard]] bool empty() const noexcept {
			return size() == 0;
		}
	};

	[[nodiscard]] static bool writeBatch(sqlite3 *db, const Batch &batch);
	[[nodiscard]] static bool bindDeleted(sqlite3 *db, const DeletedRecord &record);
	[[nodiscard]] static bool bindRevision(sqlite3 *db, const EditedRevision &revision);
	[[nodiscard]] static bool bindReadState(sqlite3 *db, const ReadState &state);
	[[nodiscard]] static bool bindStoryRead(sqlite3 *db, const StoryRead &read);
	[[nodiscard]] static bool bindEmbedding(sqlite3 *db, const EmbeddingRecord &record);
	[[nodiscard]] static bool bindFts(sqlite3 *db, const FtsRecord &record);
	[[nodiscard]] static bool bindMessageIndex(
		sqlite3 *db,
		FtsRecord &record,
		TopicRootId topicRootId,
		std::int64_t &rowId);

	void tickerLoop();
	[[nodiscard]] Batch takeBatch();

	mutable std::mutex _mutex;
	std::mutex _flushMutex;
	std::condition_variable _wake;
	Batch _pending;
	std::thread _ticker;
	bool _running = false;
	bool _flushNow = false;
	std::atomic<bool> _mounted{ false };
	std::atomic<bool> _accepting{ false };
	std::atomic<bool> _suspended{ false };
};

// ---------------------------------------------------------------------------
// Convenience read/write facade used by Modules A, B, C and D.
// Every method is safe to call from any thread.
// ---------------------------------------------------------------------------
class Storage final {
public:
	[[nodiscard]] static MsgId getLocalReadMaxId(
		AccountId accountId,
		PeerId peerId,
		TopicRootId topicRootId = kNoTopic);
	static void setLocalReadMaxId(
		AccountId accountId,
		PeerId peerId,
		TopicRootId topicRootId,
		MsgId maxId);
	static void setServerReadMaxId(
		AccountId accountId,
		PeerId peerId,
		TopicRootId topicRootId,
		MsgId maxId);
	[[nodiscard]] static ReadState readState(
		AccountId accountId,
		PeerId peerId,
		TopicRootId topicRootId = kNoTopic);
	[[nodiscard]] static std::vector<ReadState> allReadStates(
		AccountId accountId);
	[[nodiscard]] static std::vector<StoryRead> allStoryReads(
		AccountId accountId);

	[[nodiscard]] static std::optional<DeletedRecord> deletedMessage(
		AccountId accountId,
		PeerId peerId,
		MsgId msgId);
	[[nodiscard]] static std::vector<DeletedRecord> deletedInRange(
		AccountId accountId,
		PeerId peerId,
		TopicRootId topicRootId,
		MessageIdRange range);
	[[nodiscard]] static std::vector<DeletedRecord> deletedInPeerRange(
		AccountId accountId,
		PeerId peerId,
		MessageIdRange range);
	[[nodiscard]] static std::vector<EditedRevision> revisionsFor(
		AccountId accountId,
		PeerId peerId,
		MsgId msgId);
	[[nodiscard]] static std::vector<DeletedRecord> allDeletedFor(
		AccountId accountId,
		PeerId peerId);

	[[nodiscard]] static QString pluginSetting(
		const QString &pluginId,
		const QString &key,
		const QString &fallback = QString());
	static void setPluginSetting(
		const QString &pluginId,
		const QString &key,
		const QString &valueJson);

	[[nodiscard]] static QByteArray archiveMeta(const QString &key);
	static void setArchiveMeta(const QString &key, const QByteArray &value);

	[[nodiscard]] static std::int64_t messageRowId(
		AccountId accountId,
		PeerId peerId,
		MsgId msgId);
};

} // namespace Spark
