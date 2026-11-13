// Spark Desktop - Module D.4: hybrid vector + lexical search.
//
// All SQLite access goes through Database::instance().withHandle<T>() from
// HybridSearch::Impl::worker. vec0 KNN is partitioned by peer_id, so an
// all-chats query enumerates the distinct partitions and merges by distance.
// FTS5 BM25 (trigram tokenizer) supplies the lexical side; both ranked lists
// are fused with Reciprocal Rank Fusion (kRrfK = 60).
#include "spark/ai/spark_hybrid_search.h"

#include "spark/ai/spark_embedding_engine.h"
#include "spark/spark_host.h"
#include "spark/spark_settings.h"
#include "spark/storage/spark_database.h"

#include <sqlite3.h>

#include <QtCore/QString>
#include <QtCore/QVector>

#include <algorithm>
#include <cstdint>
#include <future>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#if defined(SPARK_HAS_SQLITE_VEC) && (SPARK_HAS_SQLITE_VEC != 0)
#  define SPARK_HYBRID_HAS_VEC 1
#else
#  define SPARK_HYBRID_HAS_VEC 0
#endif

namespace Spark {
namespace {

// Minimal prepared-statement wrapper used only inside withHandle() lambdas.
class Statement final {
public:
	Statement(sqlite3 *db, const std::string &sql) {
		_ok = db
			&& sqlite3_prepare_v2(
				db, sql.c_str(), static_cast<int>(sql.size()),
				&_stmt, nullptr) == SQLITE_OK;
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
			_stmt, index, static_cast<sqlite3_int64>(value)) == SQLITE_OK;
	}
	[[nodiscard]] bool bindText(int index, const QString &value) {
		const QByteArray utf8 = value.toUtf8();
		return sqlite3_bind_text(
			_stmt, index, utf8.constData(), utf8.size(),
			SQLITE_TRANSIENT) == SQLITE_OK;
	}
	[[nodiscard]] bool bindBlob(int index, const void *data, int size) {
		return sqlite3_bind_blob(
			_stmt, index, data, size, SQLITE_TRANSIENT) == SQLITE_OK;
	}
	[[nodiscard]] bool stepRow() {
		return sqlite3_step(_stmt) == SQLITE_ROW;
	}
	[[nodiscard]] std::int64_t columnInt(int index) const {
		return static_cast<std::int64_t>(sqlite3_column_int64(_stmt, index));
	}
	[[nodiscard]] double columnDouble(int index) const {
		return sqlite3_column_double(_stmt, index);
	}
	[[nodiscard]] QString columnText(int index) const {
		const auto *text = reinterpret_cast<const char *>(
			sqlite3_column_text(_stmt, index));
		const int size = sqlite3_column_bytes(_stmt, index);
		return text ? QString::fromUtf8(text, size) : QString();
	}

private:
	sqlite3_stmt *_stmt = nullptr;
	bool _ok = false;
};

[[nodiscard]] bool TableExists(sqlite3 *db, const char *name) {
	Statement statement(db,
		std::string("SELECT 1 FROM sqlite_master WHERE type = 'table' "
			"AND name = '") + name + "';");
	return statement.ok() && statement.stepRow();
}

[[nodiscard]] bool AllZero(const Embedding &embedding) noexcept {
	return std::all_of(embedding.begin(), embedding.end(),
		[](std::int8_t v) { return v == 0; });
}

// Wrap a trigram FTS5 MATCH expression in double quotes (doubling any inner
// quotes) so the tokenizer generates the correct 3-character gram sequence.
[[nodiscard]] QString FtsPhrase(const QString &query) {
	QString escaped = query;
	escaped.replace(QLatin1Char('"'), QStringLiteral("\"\""));
	return QStringLiteral("\"") + escaped + QStringLiteral("\"");
}

struct FtsRow {
	RowId rowid = 0;
	PeerId peer = 0;
	MsgId msg = 0;
	QString text;
};

struct VecRow {
	RowId rowid = 0;
	double distance = 0.0;
};

struct Meta {
	PeerId peer = 0;
	MsgId msg = 0;
	QString text;
};

} // namespace

struct HybridSearch::Impl {
	AsyncQueue worker;
};

HybridSearch::HybridSearch() : _impl(std::make_unique<Impl>()) {
}

HybridSearch::~HybridSearch() {
	_impl->worker.stop();
}

HybridSearch &HybridSearch::instance() {
	static HybridSearch search;
	return search;
}

QVector<SearchHit> HybridSearch::runSearch(
		const QString &query,
		int limit,
		PeerId peerFilter) {
	QVector<SearchHit> empty;
	const QString trimmed = query.trimmed();
	if (trimmed.isEmpty() || limit <= 0) {
		return empty;
	}
	// Make sure freshly indexed messages are visible to this query.
	StorageQueue::instance().flush();
	const int candidateLimit = limit * 4 + 20;

	// ---- Lexical: FTS5 BM25 ----------------------------------------------
	auto ftsRows = Database::instance().withHandle<std::vector<FtsRow>>(
		[trimmed, candidateLimit](sqlite3 *db) -> std::vector<FtsRow> {
			std::vector<FtsRow> rows;
			if (!db || !TableExists(db, "spark_msg_fts")) {
				return rows;
			}
			const std::string sql =
				"SELECT rowid, peer_id, msg_id, text_plain FROM spark_msg_fts "
				"WHERE spark_msg_fts MATCH ? ORDER BY bm25(spark_msg_fts) "
				"LIMIT " + std::to_string(candidateLimit) + ";";
			Statement statement(db, sql);
			if (!statement.ok()
				|| !statement.bindText(1, FtsPhrase(trimmed))) {
				return rows;
			}
			while (statement.stepRow()) {
				FtsRow row;
				row.rowid = statement.columnInt(0);
				row.peer = statement.columnInt(1);
				row.msg = statement.columnInt(2);
				row.text = statement.columnText(3);
				rows.push_back(std::move(row));
			}
			return rows;
		});

	// Trigram needs >= 3 characters; short queries fall back to a substring
	// scan over the message index so search stays useful for "ok", "hi", etc.
	if (ftsRows.empty()) {
		ftsRows = Database::instance().withHandle<std::vector<FtsRow>>(
			[trimmed, candidateLimit](sqlite3 *db) -> std::vector<FtsRow> {
				std::vector<FtsRow> rows;
				if (!db) {
					return rows;
				}
				Statement statement(db,
					"SELECT msg_rowid, peer_id, msg_id, text_plain "
					"FROM spark_msg_index WHERE text_plain LIKE ? LIMIT "
					+ std::to_string(candidateLimit) + ";");
				const QString pattern =
					QStringLiteral("%") + trimmed + QStringLiteral("%");
				if (!statement.ok() || !statement.bindText(1, pattern)) {
					return rows;
				}
				while (statement.stepRow()) {
					FtsRow row;
					row.rowid = statement.columnInt(0);
					row.peer = statement.columnInt(1);
					row.msg = statement.columnInt(2);
					row.text = statement.columnText(3);
					rows.push_back(std::move(row));
				}
				return rows;
			});
	}

	// ---- Semantic: vec0 KNN (optional) -----------------------------------
	std::vector<VecRow> vecRows;
	bool wantSemantic = false;
#if SPARK_HYBRID_HAS_VEC
	wantSemantic = SparkSettings::semanticSearchEnabled();
#endif
	if (wantSemantic) {
		const bool vecReady = Database::instance().withHandle<bool>(
			[](sqlite3 *db) {
				return db && TableExists(db, "spark_msg_vec");
			});
		if (vecReady) {
			const Embedding queryVector =
				EmbeddingEngine::instance().embed(trimmed);
			if (queryVector.size() == kEmbeddingDimensions
				&& !AllZero(queryVector)) {
				auto peers = Database::instance().withHandle<std::vector<PeerId>>(
					[peerFilter](sqlite3 *db) -> std::vector<PeerId> {
						std::vector<PeerId> out;
						if (!db) {
							return out;
						}
						if (peerFilter != 0) {
							out.push_back(peerFilter);
							return out;
						}
						Statement statement(db,
							"SELECT DISTINCT peer_id FROM spark_msg_index;");
						if (statement.ok()) {
							while (statement.stepRow()) {
								out.push_back(statement.columnInt(0));
							}
						}
						return out;
					});
				for (const PeerId peer : peers) {
					auto partition =
						Database::instance().withHandle<std::vector<VecRow>>(
						[queryVector, peer, candidateLimit](sqlite3 *db)
							-> std::vector<VecRow> {
							std::vector<VecRow> out;
							if (!db) {
								return out;
							}
							// Correct vec0 KNN syntax: `embedding MATCH ?`,
							// `k = <literal>` and the PARTITION KEY constraint.
							const std::string sql =
								"SELECT msg_rowid, distance FROM spark_msg_vec "
								"WHERE embedding MATCH ? AND k = "
								+ std::to_string(candidateLimit)
								+ " AND peer_id = ?;";
							Statement statement(db, sql);
							if (!statement.ok()
								|| !statement.bindBlob(
									1,
									queryVector.data(),
									static_cast<int>(queryVector.size()))
								|| !statement.bindInt(2, peer)) {
								return out;
							}
							while (statement.stepRow()) {
								out.push_back(VecRow{
									statement.columnInt(0),
									statement.columnDouble(1),
								});
							}
							return out;
						});
					for (auto &row : partition) {
						vecRows.push_back(row);
					}
				}
				std::sort(vecRows.begin(), vecRows.end(),
					[](const VecRow &a, const VecRow &b) {
						return a.distance < b.distance;
					});
				if (static_cast<int>(vecRows.size()) > candidateLimit) {
					vecRows.resize(static_cast<std::size_t>(candidateLimit));
				}
			}
		}
	}

	// Fetch metadata for vector hits that are not in the lexical top-N.
	std::vector<RowId> needMeta;
	needMeta.reserve(vecRows.size());
	for (const auto &row : vecRows) {
		needMeta.push_back(row.rowid);
	}
	auto metaMap =
		Database::instance().withHandle<std::unordered_map<RowId, Meta>>(
		[ids = std::move(needMeta)](sqlite3 *db)
			-> std::unordered_map<RowId, Meta> {
			std::unordered_map<RowId, Meta> out;
			if (!db) {
				return out;
			}
			for (const RowId id : ids) {
				Statement statement(db,
					"SELECT peer_id, msg_id, text_plain FROM spark_msg_index "
					"WHERE msg_rowid = ?;");
				if (statement.ok()
					&& statement.bindInt(1, id)
					&& statement.stepRow()) {
					Meta meta;
					meta.peer = statement.columnInt(0);
					meta.msg = statement.columnInt(1);
					meta.text = statement.columnText(2);
					out.emplace(id, std::move(meta));
				}
			}
			return out;
		});

	// ---- Reciprocal Rank Fusion ------------------------------------------
	// score = 1/(kRrfK + r_vec) + 1/(kRrfK + r_fts)
	std::unordered_map<RowId, SearchHit> fused;
	int vectorRank = 1;
	for (const auto &row : vecRows) {
		auto &hit = fused[row.rowid];
		hit.msgRowId = row.rowid;
		hit.vectorRank = vectorRank;
		hit.score += 1.0F / static_cast<float>(kRrfK + vectorRank);
		hit.source = SearchSource::Semantic;
		++vectorRank;
	}
	int lexicalRank = 1;
	for (const auto &row : ftsRows) {
		if (peerFilter != 0 && row.peer != peerFilter) {
			continue;
		}
		auto &hit = fused[row.rowid];
		if (hit.msgRowId == 0) {
			hit.msgRowId = row.rowid;
		}
		hit.peerId = row.peer;
		hit.msgId = row.msg;
		hit.textPlain = row.text;
		hit.lexicalRank = lexicalRank;
		hit.score += 1.0F / static_cast<float>(kRrfK + lexicalRank);
		if (hit.vectorRank == 0) {
			hit.source = SearchSource::Lexical;
		}
		++lexicalRank;
	}
	for (auto &[rowid, hit] : fused) {
		if (hit.peerId == 0 && hit.textPlain.isEmpty()) {
			const auto it = metaMap.find(rowid);
			if (it != metaMap.end()) {
				hit.peerId = it->second.peer;
				hit.msgId = it->second.msg;
				hit.textPlain = it->second.text;
			}
		}
	}

	QVector<SearchHit> result;
	result.reserve(static_cast<int>(fused.size()));
	for (auto &[rowid, hit] : fused) {
		if (peerFilter != 0 && hit.peerId != peerFilter) {
			continue;
		}
		result.push_back(hit);
	}
	std::sort(result.begin(), result.end()); // SearchHit::operator< (desc)
	if (result.size() > limit) {
		result.resize(limit);
	}
	return result;
}

QVector<SearchHit> HybridSearch::search(
		const QString &query,
		int limit,
		PeerId peerFilter) {
	auto promise = std::make_shared<std::promise<QVector<SearchHit>>>();
	auto future = promise->get_future();
	_impl->worker.post([this, promise, query, limit, peerFilter]() {
		promise->set_value(runSearch(query, limit, peerFilter));
	});
	return future.get();
}

void HybridSearch::runIndex(
		const QVector<FtsRecord> &records,
		TopicRootId topicRootId) {
	if (records.isEmpty()) {
		return;
	}
	auto &queue = StorageQueue::instance();
	// Phase 1: create / update the stable message-index rows (with topic).
	for (const auto &record : records) {
		queue.upsertMessageIndex(record, topicRootId);
	}
	queue.flush(); // commit so messageRowId() can resolve the rowids

	const AccountId accountId = host().activeAccountId();
	struct Keyed {
		RowId rowid;
		FtsRecord record;
	};
	std::vector<Keyed> keyed;
	keyed.reserve(static_cast<std::size_t>(records.size()));
	for (const auto &record : records) {
		const RowId rowid = Storage::messageRowId(
			accountId, record.peerId, record.msgId);
		if (rowid != 0) {
			keyed.push_back(Keyed{ rowid, record });
		}
	}

	bool wantSemantic = false;
#if SPARK_HYBRID_HAS_VEC
	wantSemantic = SparkSettings::semanticSearchEnabled();
#endif

	// Phase 2: enqueue FTS rows (with a resolved rowid so the writer does not
	// overwrite topic_root_id) and, optionally, int8[384] vector rows.
	for (const auto &entry : keyed) {
		FtsRecord fts = entry.record;
		fts.msgRowId = entry.rowid;
		queue.enqueueFts(fts);
		if (wantSemantic) {
			const Embedding vector =
				EmbeddingEngine::instance().embed(fts.textPlain);
			if (vector.size() == kEmbeddingDimensions && !AllZero(vector)) {
				queue.enqueueEmbedding(EmbeddingRecord{
					entry.rowid,
					fts.peerId,
					vector,
				});
			}
		}
	}
	queue.flush();
}

void HybridSearch::indexMessage(
		FtsRecord record,
		TopicRootId topicRootId) {
	QVector<FtsRecord> one;
	one.push_back(std::move(record));
	_impl->worker.post([this, one, topicRootId]() {
		runIndex(one, topicRootId);
	});
}

void HybridSearch::indexMessages(
		const QVector<FtsRecord> &records,
		TopicRootId topicRootId) {
	_impl->worker.post([this, records, topicRootId]() {
		runIndex(records, topicRootId);
	});
}

} // namespace Spark
