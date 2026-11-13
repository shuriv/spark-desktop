// Spark Desktop - Module D.4: hybrid vector + lexical search.
//
// A vec0 KNN query over spark_msg_vec (partitioned by peer_id) is fused with a
// BM25 FTS5 trigram query over spark_msg_fts using Reciprocal Rank Fusion:
//   score = 1/(kRrfK + r_vec) + 1/(kRrfK + r_fts),  kRrfK = 60
// All SQLite access goes through Spark::Database::instance().withHandle<T>()
// on HybridSearch's own worker, never on the Qt GUI thread. When semantic
// search is disabled or sqlite-vec is unavailable the implementation degrades
// to a complete pure-FTS5 query.
#pragma once

#include "spark/spark_async.h"
#include "spark/spark_types.h"

#include <QtCore/QString>
#include <QtCore/QVector>

#include <memory>

namespace Spark {

class HybridSearch final {
public:
	static HybridSearch &instance();

	// peerFilter == 0 searches every chat; otherwise only that peer's partition
	// is queried. Returns at most `limit` hits sorted by fused score desc.
	[[nodiscard]] QVector<SearchHit> search(
		AccountId accountId,
		const QString &query,
		int limit,
		PeerId peerFilter);

	// Index one / many incoming messages. The FTS text, the message-index row
	// and the (optional) embedding are enqueued through StorageQueue; nothing
	// touches SQLite synchronously on the GUI thread.
	void indexMessage(FtsRecord record, TopicRootId topicRootId);
	void indexMessages(const QVector<FtsRecord> &records, TopicRootId topicRootId);

private:
	HybridSearch();
	~HybridSearch();
	HybridSearch(const HybridSearch &) = delete;
	HybridSearch &operator=(const HybridSearch &) = delete;

	struct Impl;
	std::unique_ptr<Impl> _impl;

	[[nodiscard]] QVector<SearchHit> runSearch(
		AccountId accountId,
		const QString &query,
		int limit,
		PeerId peerFilter);
	void runIndex(const QVector<FtsRecord> &records, TopicRootId topicRootId);
};

} // namespace Spark
