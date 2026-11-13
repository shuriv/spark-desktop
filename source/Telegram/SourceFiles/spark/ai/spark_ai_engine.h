// Spark Desktop - Module D/E: the on-device AI facade / orchestrator.
//
// Spark::Ai::Engine is the single entry point used by the Spark UI patches and
// the command palette. Every GGML/ONNX/SQLite operation is posted to a
// dedicated worker; tokens are marshalled back to the Qt main thread through
// host().runOnMain() plus pushTranslationToken()/finishTranslation().
#pragma once

#include "spark/spark_async.h"
#include "spark/spark_types.h"

#include <QtCore/QString>
#include <QtCore/QVector>

#include <rpl/event_stream.h>
#include <rpl/producer.h>

#include <atomic>
#include <memory>

namespace Spark {
namespace Ai {

class Engine final {
public:
	static Engine &instance();

	// Bring the worker + lazy engines up / tear them down. Idempotent.
	void start();
	void stop();
	[[nodiscard]] bool running() const noexcept;

	// Streaming translation. Returns the token producer immediately; inference
	// runs on the worker and each token is delivered on the main thread.
	[[nodiscard]] rpl::producer<QString> translateStream(
		const QString &text,
		const QString &targetLanguage);

	// Summarize unread messages into a digest with clickable tg://privatepost /
	// HistoryItem jump links appended for every cited message.
	[[nodiscard]] QString digest(
		const QVector<MessageSnapshot> &unread,
		int maxMessages);

	[[nodiscard]] QString rewrite(const QString &text, const QString &tone);
	[[nodiscard]] QString transcribe(const QString &mediaPath);

	// Feeds the hybrid index (FTS5 + optional vec0) for an incoming snapshot.
	void indexIncoming(const MessageSnapshot &snapshot);

	[[nodiscard]] QVector<SearchHit> semanticSearch(
		const QString &query,
		int limit,
		PeerId peerFilter);

private:
	Engine();
	~Engine();
	Engine(const Engine &) = delete;
	Engine &operator=(const Engine &) = delete;

	struct Impl;
	std::unique_ptr<Impl> _impl;
};

} // namespace Ai
} // namespace Spark
