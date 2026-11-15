#include "spark/ai/spark_hybrid_search.h"

#include "spark/ai/spark_embedding_engine.h"
#include "spark/spark_settings.h"
#include "spark/storage/spark_database.h"

#include <sqlite3.h>

#include <algorithm>
#include <chrono>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace Spark {
namespace {

class Statement final {
public:
	Statement(sqlite3 *db, const std::string &sql) {
		if (db) {
			_ok = sqlite3_prepare_v2(db, sql.c_str(),
				static_cast<int>(sql.size()), &_statement, nullptr) == SQLITE_OK;
		}
	}
	~Statement() {
		if (_statement) {
			sqlite3_finalize(_statement);
		}
	}
	Statement(const Statement &) = delete;
	Statement &operator=(const Statement &) = delete;
	[[nodiscard]] bool ok() const { return _ok && _statement; }
	[[nodiscard]] bool bindInt(int index, std::int64_t value) {
		return sqlite3_bind_int64(_statement, index, value) == SQLITE_OK;
	}
	[[nodiscard]] bool bindText(int index, const QString &value) {
		const auto bytes = value.toUtf8();
		return sqlite3_bind_text(_statement, index, bytes.constData(),
			static_cast<int>(bytes.size()), SQLITE_TRANSIENT) == SQLITE_OK;
	}
	[[nodiscard]] bool bindBlob(int index, const Embedding &value) {
		return sqlite3_bind_blob(_statement, index, value.data(),
			static_cast<int>(value.size()), SQLITE_TRANSIENT) == SQLITE_OK;
	}
	[[nodiscard]] bool row() { return sqlite3_step(_statement) == SQLITE_ROW; }
	[[nodiscard]] std::int64_t integer(int index) const {
		return sqlite3_column_int64(_statement, index);
	}
	[[nodiscard]] double real(int index) const {
		return sqlite3_column_double(_statement, index);
	}
	[[nodiscard]] QString text(int index) const {
		const auto bytes = reinterpret_cast<const char *>(sqlite3_column_text(_statement, index));
		return bytes ? QString::fromUtf8(bytes, sqlite3_column_bytes(_statement, index)) : QString();
	}

private:
	sqlite3_stmt *_statement = nullptr;
	bool _ok = false;

};

[[nodiscard]] bool TableExists(sqlite3 *db, const char *name) {
	Statement statement(db, "SELECT 1 FROM sqlite_master WHERE type='table' AND name='"
		+ std::string(name) + "';");
	return statement.ok() && statement.row();
}

[[nodiscard]] bool Nonzero(const Embedding &value) {
	return value.size() == kEmbeddingDimensions
		&& std::any_of(value.begin(), value.end(), [](auto component) { return component != 0; });
}

[[nodiscard]] QString Phrase(QString value) {
	value.replace(QLatin1Char('"'), QStringLiteral("\"\""));
	return QStringLiteral("\"") + value + QStringLiteral("\"");
}

[[nodiscard]] QString Substring(QString value) {
	value.replace(QStringLiteral("\\"), QStringLiteral("\\\\"));
	value.replace(QStringLiteral("%"), QStringLiteral("\\%"));
	value.replace(QStringLiteral("_"), QStringLiteral("\\_"));
	return QStringLiteral("%") + value + QStringLiteral("%");
}

[[nodiscard]] SearchHit ReadHit(Statement &statement, AccountId accountId) {
	SearchHit hit;
	hit.msgRowId = statement.integer(0);
	hit.peerId = statement.integer(1);
	hit.msgId = statement.integer(2);
	hit.topicRootId = statement.integer(3);
	hit.textPlain = statement.text(4);
	hit.accountId = accountId;
	return hit;
}

struct VectorRow {
	RowId rowId = 0;
	double distance = 0.;
};

}

struct HybridSearch::Impl {
	AsyncQueue worker;
};

HybridSearch::HybridSearch() : _impl(std::make_unique<Impl>()) {
}

HybridSearch::~HybridSearch() {
	_impl->worker.stop();
}

HybridSearch &HybridSearch::instance() {
	static HybridSearch result;
	return result;
}

QVector<SearchHit> HybridSearch::runSearch(
		AccountId accountId,
		const QString &query,
		int limit,
		PeerId peerFilter) {
	const auto trimmed = query.trimmed();
	if (!accountId || trimmed.isEmpty() || limit <= 0
		|| !StorageQueue::instance().waitForMount(std::chrono::milliseconds(1000))) {
		return {};
	}
	limit = (std::min)(limit, 100);
	const auto candidateLimit = limit * 4 + 20;
	StorageQueue::instance().flush();
	const auto lexical = Database::instance().withHandle<QVector<SearchHit>>([=](sqlite3 *db) {
		QVector<SearchHit> rows;
		if (!db) {
			return rows;
		}
		const auto scope = std::string(" AND i.account_id=? AND (?=0 OR i.peer_id=?) ");
		if (TableExists(db, "spark_msg_fts")) {
			Statement statement(db,
				"SELECT i.msg_rowid,i.peer_id,i.msg_id,i.topic_root_id,i.text_plain "
				"FROM spark_msg_fts JOIN spark_msg_index AS i ON i.msg_rowid=spark_msg_fts.rowid "
				"WHERE spark_msg_fts MATCH ?" + scope
				+ "ORDER BY bm25(spark_msg_fts),i.msg_rowid DESC LIMIT ?;");
			if (statement.ok() && statement.bindText(1, Phrase(trimmed))
				&& statement.bindInt(2, accountId) && statement.bindInt(3, peerFilter)
				&& statement.bindInt(4, peerFilter) && statement.bindInt(5, candidateLimit)) {
				while (statement.row()) {
					rows.push_back(ReadHit(statement, accountId));
				}
			}
		}
		if (rows.isEmpty()) {
			Statement statement(db,
				"SELECT i.msg_rowid,i.peer_id,i.msg_id,i.topic_root_id,i.text_plain "
				"FROM spark_msg_index AS i WHERE i.text_plain LIKE ? ESCAPE '\\'" + scope
				+ "ORDER BY i.msg_rowid DESC LIMIT ?;");
			if (statement.ok() && statement.bindText(1, Substring(trimmed))
				&& statement.bindInt(2, accountId) && statement.bindInt(3, peerFilter)
				&& statement.bindInt(4, peerFilter) && statement.bindInt(5, candidateLimit)) {
				while (statement.row()) {
					rows.push_back(ReadHit(statement, accountId));
				}
			}
		}
		return rows;
	});

	std::vector<VectorRow> vectors;
#if defined(SPARK_HAS_SQLITE_VEC) && SPARK_HAS_SQLITE_VEC
	if (SparkSettings::semanticSearchEnabled()) {
		const auto vector = EmbeddingEngine::instance().embed(QStringLiteral("query: ") + trimmed);
		if (Nonzero(vector)) {
			vectors = Database::instance().withHandle<std::vector<VectorRow>>([=](sqlite3 *db) {
				std::vector<VectorRow> rows;
				if (!db || !TableExists(db, "spark_msg_vec_accounts")) {
					return rows;
				}
				std::vector<PeerId> peers;
				if (peerFilter) {
					peers.push_back(peerFilter);
				} else {
					Statement partitions(db, "SELECT DISTINCT peer_id FROM spark_msg_index WHERE account_id=?;");
					if (partitions.ok() && partitions.bindInt(1, accountId)) {
						while (partitions.row()) {
							peers.push_back(partitions.integer(0));
						}
					}
				}
				for (const auto peer : peers) {
					Statement statement(db,
						"SELECT msg_rowid,distance FROM spark_msg_vec_accounts "
						"WHERE embedding MATCH vec_int8(?) AND k=" + std::to_string(candidateLimit)
						+ " AND account_id=? AND peer_id=?;");
					if (statement.ok() && statement.bindBlob(1, vector)
						&& statement.bindInt(2, accountId) && statement.bindInt(3, peer)) {
						while (statement.row()) {
							rows.push_back({ statement.integer(0), statement.real(1) });
						}
					}
				}
				return rows;
			});
		}
	}
#endif
	std::sort(vectors.begin(), vectors.end(), [](const auto &a, const auto &b) {
		return a.distance < b.distance || (a.distance == b.distance && a.rowId > b.rowId);
	});
	if (vectors.size() > static_cast<std::size_t>(candidateLimit)) {
		vectors.resize(candidateLimit);
	}
	std::unordered_map<RowId, SearchHit> fused;
	for (auto i = 0; i < lexical.size(); ++i) {
		auto hit = lexical[i];
		hit.lexicalRank = i + 1;
		hit.score = 1.F / static_cast<float>(kRrfK + hit.lexicalRank);
		fused.emplace(hit.msgRowId, std::move(hit));
	}
	const auto metadata = Database::instance().withHandle<QVector<SearchHit>>([=](sqlite3 *db) {
		QVector<SearchHit> rows;
		for (const auto &vector : vectors) {
			Statement statement(db,
				"SELECT msg_rowid,peer_id,msg_id,topic_root_id,text_plain FROM spark_msg_index "
				"WHERE msg_rowid=? AND account_id=? AND (?=0 OR peer_id=?);");
			if (statement.ok() && statement.bindInt(1, vector.rowId)
				&& statement.bindInt(2, accountId) && statement.bindInt(3, peerFilter)
				&& statement.bindInt(4, peerFilter) && statement.row()) {
				rows.push_back(ReadHit(statement, accountId));
			}
		}
		return rows;
	});
	for (auto i = 0; i < metadata.size(); ++i) {
		const auto &value = metadata[i];
		auto [position, inserted] = fused.try_emplace(value.msgRowId, value);
		auto &hit = position->second;
		hit.vectorRank = i + 1;
		hit.source = SearchSource::Semantic;
		hit.score += 1.F / static_cast<float>(kRrfK + hit.vectorRank);
	}
	QVector<SearchHit> result;
	for (const auto &[rowId, hit] : fused) {
		if (hit.accountId == accountId && hit.peerId && hit.msgId) {
			result.push_back(hit);
		}
	}
	std::sort(result.begin(), result.end(), [](const auto &a, const auto &b) {
		return a.score > b.score || (a.score == b.score && a.msgRowId > b.msgRowId);
	});
	if (result.size() > limit) {
		result.resize(limit);
	}
	return result;
}

QVector<SearchHit> HybridSearch::search(
		AccountId accountId,
		const QString &query,
		int limit,
		PeerId peerFilter) {
	return runSearch(accountId, query, limit, peerFilter);
}

void HybridSearch::runIndex(const QVector<FtsRecord> &records, TopicRootId topicRootId) {
	auto &queue = StorageQueue::instance();
	if (!queue.waitForMount(std::chrono::milliseconds(5000))) {
		return;
	}
	for (auto record : records) {
		if (!record.accountId || !record.peerId || !record.msgId) {
			continue;
		}
		record.topicRootId = topicRootId;
		queue.upsertMessageIndex(record, topicRootId);
		queue.enqueueFts(record);
	}
	queue.flush();
#if defined(SPARK_HAS_SQLITE_VEC) && SPARK_HAS_SQLITE_VEC
	if (SparkSettings::semanticSearchEnabled()) {
		for (const auto &record : records) {
			if (!record.accountId || !record.peerId || !record.msgId) {
				continue;
			}
			const auto rowId = Storage::messageRowId(record.accountId, record.peerId, record.msgId);
			if (!rowId) {
				continue;
			}
			const auto vector = EmbeddingEngine::instance().embed(QStringLiteral("passage: ") + record.textPlain);
			if (Nonzero(vector)) {
				queue.enqueueEmbedding({ rowId, record.peerId, vector, record.accountId });
			}
		}
		queue.flush();
	}
#endif
}

void HybridSearch::indexMessage(FtsRecord record, TopicRootId topicRootId) {
	indexMessages(QVector<FtsRecord>{ std::move(record) }, topicRootId);
}

void HybridSearch::indexMessages(const QVector<FtsRecord> &records, TopicRootId topicRootId) {
	_impl->worker.post([this, records, topicRootId] { runIndex(records, topicRootId); });
}

}
