// Spark Desktop - Module D/E: on-device AI orchestrator.
//
// This is the ONLY class the UI patches / command palette talk to. Every
// GGML/ONNX/SQLite operation is posted to Impl::worker; translation tokens are
// marshalled back to the Qt main thread via host().runOnMain() and delivered
// through pushTranslationToken()/finishTranslation() plus an rpl stream.
#include "spark/ai/spark_ai_engine.h"

#include "spark/ai/spark_embedding_engine.h"
#include "spark/ai/spark_hybrid_search.h"
#include "spark/ai/spark_llama_engine.h"
#include "spark/ai/spark_whisper_engine.h"
#include "spark/spark_host.h"
#include "spark/spark_settings.h"

#include <QtCore/QString>
#include <QtCore/QVector>

#include <algorithm>
#include <atomic>
#include <functional>
#include <future>
#include <utility>

namespace Spark {
namespace Ai {
namespace {

constexpr int kDefaultMaxTokens = 512;
constexpr int kDefaultDigestMessages = 40;

// A deterministic, LLM-free digest used when no GGUF model is available so the
// command palette still produces useful, fully offline output.
[[nodiscard]] QString FallbackDigest(const QVector<MessageSnapshot> &head) {
	QStringList bullets;
	for (const auto &s : head) {
		const QString clean = s.textPlain.simplified();
		bullets.push_back(QStringLiteral("- msg %1: %2")
			.arg(static_cast<qlonglong>(s.msgId))
			.arg(clean.isEmpty()
				? QStringLiteral("(media / no text)")
				: clean.left(140)));
	}
	return bullets.join(QLatin1Char('\n'));
}

// Clickable jump link for a cited message. Channels/supergroups (negative or
// large peer ids) use tg://privatepost; ordinary chats use a tg://openmessage
// HistoryItem jump. Both are handled by tdesktop's link resolver / host hook.
[[nodiscard]] QString JumpLink(const MessageSnapshot &s) {
	const qlonglong peer = static_cast<qlonglong>(s.peerId);
	const qlonglong msg = static_cast<qlonglong>(s.msgId);
	// Telegram channel / supergroup ids are negative; user & basic-group chats
	// are positive and resolve through the HistoryItem jump link instead.
	const bool channelLike = s.peerId < 0;
	const QString url = channelLike
		? QStringLiteral("tg://privatepost?channel=%1&post=%2")
			.arg(peer).arg(msg)
		: QStringLiteral("tg://openmessage?user_id=%1&msg_id=%2")
			.arg(peer).arg(msg);
	const QString label = QStringLiteral("msg %1").arg(msg);
	const QString excerpt = s.textPlain.simplified().left(60);
	return QStringLiteral("- [%1](%2)%3\n")
		.arg(label,
			url,
			excerpt.isEmpty() ? QString() : QStringLiteral(" — ") + excerpt);
}

[[nodiscard]] QString BuildDigest(
		const QVector<MessageSnapshot> &unread,
		int maxMessages) {
	const int count = (std::max)(0,
		(std::min)(maxMessages <= 0
			? kDefaultDigestMessages
			: maxMessages,
			static_cast<int>(unread.size())));
	QVector<MessageSnapshot> head;
	head.reserve(count);
	for (int i = 0; i < count; ++i) {
		head.push_back(unread.at(i));
	}
	const QString prompt = LlamaEngine::buildDigestPrompt(head, count);
	QString summary = LlamaEngine::instance().generate(
		prompt, std::function<bool(QString)>{}, kDefaultMaxTokens);
	summary = summary.trimmed();
	if (summary.isEmpty()) {
		summary = FallbackDigest(head);
	}
	QString out = summary;
	out += QStringLiteral("\n\nJump to messages:\n");
	for (const auto &s : head) {
		out += JumpLink(s);
	}
	return out;
}

} // namespace

struct Engine::Impl {
	AsyncQueue worker;
	std::atomic<bool> running{ false };
	rpl::event_stream<QString> translationTokens;
	QString lastTranslation; // diagnostic: full result of the last translation
};

Engine::Engine() : _impl(std::make_unique<Impl>()) {
}

Engine::~Engine() {
	stop();
}

Engine &Engine::instance() {
	static Engine engine;
	return engine;
}

void Engine::start() {
	bool expected = false;
	if (!_impl->running.compare_exchange_strong(expected, true)) {
		return;
	}
	// Warm up on the worker so no engine singleton (and no model load) is
	// constructed on the Qt GUI thread during the first user action.
	_impl->worker.post([]() {
		LlamaEngine::instance();
		WhisperEngine::instance();
		EmbeddingEngine::instance();
		HybridSearch::instance();
	});
}

void Engine::stop() {
	bool expected = true;
	if (!_impl->running.compare_exchange_strong(expected, false)) {
		return;
	}
	_impl->worker.drain();
}

bool Engine::running() const noexcept {
	return _impl->running.load(std::memory_order_acquire);
}

rpl::producer<QString> Engine::translateStream(
		const QString &text,
		const QString &targetLanguage) {
	auto producer = _impl->translationTokens.events();
	_impl->worker.post([this, text, targetLanguage]() {
		host().runOnMain([this]() {
			host().setTranslationBarVisible(true);
		});
		const QString prompt = LlamaEngine::buildTranslationPrompt(
			text, targetLanguage);
		const QString full = LlamaEngine::instance().generate(
			prompt,
			[this](const QString &token) -> bool {
				host().runOnMain([this, token]() {
					_impl->translationTokens.fire_copy(token);
					host().pushTranslationToken(token);
				});
				return true;
			},
			kDefaultMaxTokens);
		host().runOnMain([this, full]() {
			// `full` is consumed here: the [[nodiscard]] result drives the
			// final bar state and is retained as a diagnostic.
			_impl->lastTranslation = full;
			host().finishTranslation();
			host().setTranslationBarVisible(!full.isEmpty());
		});
	});
	return producer;
}

QString Engine::digest(
		const QVector<MessageSnapshot> &unread,
		int maxMessages) {
	auto promise = std::make_shared<std::promise<QString>>();
	auto future = promise->get_future();
	_impl->worker.post([promise, unread, maxMessages]() {
		promise->set_value(BuildDigest(unread, maxMessages));
	});
	return future.get();
}

QString Engine::rewrite(const QString &text, const QString &tone) {
	auto promise = std::make_shared<std::promise<QString>>();
	auto future = promise->get_future();
	_impl->worker.post([promise, text, tone]() {
		const QString prompt = LlamaEngine::buildRewritePrompt(text, tone);
		QString polished = LlamaEngine::instance().generate(
			prompt, std::function<bool(QString)>{}, kDefaultMaxTokens);
		polished = polished.trimmed();
		// Graceful offline fallback: never lose the user's draft.
		if (polished.isEmpty()) {
			polished = text;
		}
		promise->set_value(polished);
	});
	return future.get();
}

QString Engine::transcribe(const QString &mediaPath) {
	auto promise = std::make_shared<std::promise<QString>>();
	auto future = promise->get_future();
	_impl->worker.post([promise, mediaPath]() {
		if (!SparkSettings::voiceTranscriptionEnabled()) {
			promise->set_value(QString());
			return;
		}
		promise->set_value(
			WhisperEngine::instance().transcribeFile(mediaPath));
	});
	return future.get();
}

void Engine::indexIncoming(const MessageSnapshot &snapshot) {
	if (!snapshot.valid() || snapshot.textPlain.trimmed().isEmpty()) {
		return;
	}
	FtsRecord record;
	record.peerId = snapshot.peerId;
	record.msgId = snapshot.msgId;
	record.textPlain = snapshot.textPlain;
	const TopicRootId topic = snapshot.topicRootId;
	_impl->worker.post([record, topic]() {
		HybridSearch::instance().indexMessage(record, topic);
	});
}

QVector<SearchHit> Engine::semanticSearch(
		const QString &query,
		int limit,
		PeerId peerFilter) {
	auto promise = std::make_shared<std::promise<QVector<SearchHit>>>();
	auto future = promise->get_future();
	_impl->worker.post([promise, query, limit, peerFilter]() {
		promise->set_value(
			HybridSearch::instance().search(query, limit, peerFilter));
	});
	return future.get();
}

} // namespace Ai
} // namespace Spark
