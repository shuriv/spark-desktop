#include "spark/ai/spark_ai_engine.h"

#include "spark/ai/spark_hybrid_search.h"
#include "spark/ai/spark_llama_engine.h"
#include "spark/ai/spark_whisper_engine.h"
#include "spark/spark_host.h"
#include "spark/spark_settings.h"
#include "spark/storage/spark_database.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QMetaObject>

#include <algorithm>
#include <mutex>
#include <utility>
#include <vector>

namespace Spark::Ai {
namespace {

void Main(Task task) {
	if (const auto app = QCoreApplication::instance()) {
		if (!QMetaObject::invokeMethod(app, std::move(task), Qt::QueuedConnection)) {
			return;
		}
	}
}

[[nodiscard]] bool Allowed(
		const RequestHandle &request,
		const std::shared_ptr<std::atomic<bool>> &running) {
	return request && request->accountId != 0 && !request->cancelled.load(std::memory_order_acquire)
		&& running->load(std::memory_order_acquire);
}

void Complete(
		RequestHandle request,
		std::shared_ptr<std::atomic<bool>> running,
		TextDone done,
		QString text,
		QString error = {}) {
	Main([request, running, done = std::move(done), text = std::move(text), error = std::move(error)]() mutable {
		if (Allowed(request, running) && hasHost(request->accountId)
			&& !SparkSettings::streamerMode() && done) {
			done(std::move(text), std::move(error));
		}
	});
}

[[nodiscard]] QString Extractive(const QVector<MessageSnapshot> &messages) {
	QStringList result;
	for (const auto &message : messages) {
		result.push_back(QStringLiteral("- %1").arg(message.textPlain.simplified().left(240)));
	}
	return result.join(QLatin1Char('\n'));
}

}

struct Engine::Impl {
	AsyncQueue text;
	AsyncQueue search;
	AsyncQueue speech;
	std::shared_ptr<std::atomic<bool>> running = std::make_shared<std::atomic<bool>>(false);
	std::mutex mutex;
	std::vector<std::weak_ptr<Request>> requests;
};

Engine::Engine() : _impl(std::make_unique<Impl>()) {
}

Engine::~Engine() {
	stop();
}

Engine &Engine::instance() {
	static Engine result;
	return result;
}

void Engine::start() {
	_impl->running->store(true, std::memory_order_release);
}

void Engine::stop() {
	_impl->running->store(false, std::memory_order_release);
	cancelAll();
	_impl->text.drain();
	_impl->search.drain();
	_impl->speech.drain();
}

bool Engine::running() const noexcept {
	return _impl->running->load(std::memory_order_acquire);
}

void Engine::cancel(const RequestHandle &request) {
	if (request) {
		request->cancelled.store(true, std::memory_order_release);
	}
}

void Engine::cancelAccount(AccountId accountId) {
	const auto lock = std::lock_guard(_impl->mutex);
	for (const auto &weak : _impl->requests) {
		if (const auto request = weak.lock()) {
			if (request->accountId == accountId) {
				cancel(request);
			}
		}
	}
}

void Engine::cancelAll() {
	const auto lock = std::lock_guard(_impl->mutex);
	for (const auto &weak : _impl->requests) {
		cancel(weak.lock());
	}
}

RequestHandle Engine::beginRequest(AccountId accountId) {
	auto result = std::make_shared<Request>();
	result->accountId = accountId;
	if (!accountId || !running() || SparkSettings::streamerMode()) {
		cancel(result);
	}
	const auto lock = std::lock_guard(_impl->mutex);
	auto &requests = _impl->requests;
	requests.erase(std::remove_if(requests.begin(), requests.end(),
		[](const auto &value) { return value.expired(); }), requests.end());
	requests.push_back(result);
	return result;
}

RequestHandle Engine::requestTranslation(
		AccountId accountId, QString text, QString targetLanguage,
		TextDone done, TokenDone token) {
	const auto request = beginRequest(accountId);
	const auto alive = _impl->running;
	_impl->text.post([request, alive, text = std::move(text), targetLanguage = std::move(targetLanguage),
		done = std::move(done), token = std::move(token)]() mutable {
		if (!Allowed(request, alive)) {
			return;
		}
		try {
			if (!LlamaEngine::instance().loadModel(SparkSettings::llmModelPath())) {
				Complete(request, alive, std::move(done), {}, QStringLiteral("Local GGUF model is unavailable."));
				return;
			}
			const auto result = LlamaEngine::instance().generate(
				LlamaEngine::buildTranslationPrompt(text, targetLanguage),
				[request, alive, token](QString value) {
					if (!Allowed(request, alive)) {
						return false;
					}
					if (token) {
						Main([request, alive, token, value = std::move(value)] {
							if (Allowed(request, alive) && hasHost(request->accountId)) {
								token(value);
							}
						});
					}
					return true;
				}, 512).trimmed();
			Complete(request, alive, std::move(done), result,
				result.isEmpty() ? QStringLiteral("Local translation produced no output.") : QString());
		} catch (...) {
			Complete(request, alive, std::move(done), {}, QStringLiteral("Local translation failed."));
		}
	});
	return request;
}

RequestHandle Engine::requestRewrite(AccountId accountId, QString text, QString tone, TextDone done) {
	const auto request = beginRequest(accountId);
	const auto alive = _impl->running;
	_impl->text.post([request, alive, text = std::move(text), tone = std::move(tone), done = std::move(done)]() mutable {
		if (!Allowed(request, alive)) {
			return;
		}
		try {
			if (!LlamaEngine::instance().loadModel(SparkSettings::llmModelPath())) {
				Complete(request, alive, std::move(done), {}, QStringLiteral("Local GGUF model is unavailable; draft unchanged."));
				return;
			}
			const auto result = LlamaEngine::instance().generate(
				LlamaEngine::buildRewritePrompt(text, tone),
				[request, alive](QString) { return Allowed(request, alive); }, 512).trimmed();
			Complete(request, alive, std::move(done), result,
				result.isEmpty() ? QStringLiteral("Local rewrite produced no output; draft unchanged.") : QString());
		} catch (...) {
			Complete(request, alive, std::move(done), {}, QStringLiteral("Local rewrite failed; draft unchanged."));
		}
	});
	return request;
}

RequestHandle Engine::requestDigest(
		AccountId accountId, QVector<MessageSnapshot> unread, int maxMessages, TextDone done) {
	const auto request = beginRequest(accountId);
	const auto alive = _impl->running;
	unread.erase(std::remove_if(unread.begin(), unread.end(), [=](const auto &value) {
		return value.accountId != accountId;
	}), unread.end());
	maxMessages = std::clamp(maxMessages, 1, 40);
	if (unread.size() > maxMessages) {
		unread.resize(maxMessages);
	}
	_impl->text.post([request, alive, unread = std::move(unread), done = std::move(done)]() mutable {
		if (!Allowed(request, alive)) {
			return;
		}
		if (unread.isEmpty()) {
			Complete(request, alive, std::move(done), {}, QStringLiteral("No unread messages in this chat/topic."));
			return;
		}
		try {
			if (!LlamaEngine::instance().loadModel(SparkSettings::llmModelPath())) {
				Complete(request, alive, std::move(done), QStringLiteral("Extractive digest (GGUF unavailable):\n") + Extractive(unread));
				return;
			}
			const auto result = LlamaEngine::instance().generate(
				LlamaEngine::buildDigestPrompt(unread, static_cast<int>(unread.size())),
				[request, alive](QString) { return Allowed(request, alive); }, 512).trimmed();
			Complete(request, alive, std::move(done), result.isEmpty() ? Extractive(unread) : result);
		} catch (...) {
			Complete(request, alive, std::move(done), {}, QStringLiteral("Local digest failed."));
		}
	});
	return request;
}

RequestHandle Engine::requestTranscription(AccountId accountId, QString mediaPath, TextDone done) {
	const auto request = beginRequest(accountId);
	const auto alive = _impl->running;
	_impl->speech.post([request, alive, mediaPath = std::move(mediaPath), done = std::move(done)]() mutable {
		if (!Allowed(request, alive)) {
			return;
		}
		try {
			if (!SparkSettings::voiceTranscriptionEnabled()
				|| !WhisperEngine::instance().loadModel(SparkSettings::whisperModelPath())) {
				Complete(request, alive, std::move(done), {}, QStringLiteral("Local Whisper model is unavailable or transcription is disabled."));
				return;
			}
			const auto result = WhisperEngine::instance().transcribeFile(mediaPath,
				[request, alive] { return !Allowed(request, alive); }).trimmed();
			Complete(request, alive, std::move(done), result,
				result.isEmpty() ? QStringLiteral("No local transcription output.") : QString());
		} catch (...) {
			Complete(request, alive, std::move(done), {}, QStringLiteral("Local transcription failed."));
		}
	});
	return request;
}

RequestHandle Engine::requestSearch(
		AccountId accountId, QString query, int limit, PeerId peerFilter, SearchDone done) {
	const auto request = beginRequest(accountId);
	const auto alive = _impl->running;
	_impl->search.post([request, alive, query = std::move(query), limit, peerFilter, done = std::move(done)]() mutable {
		if (!Allowed(request, alive)) {
			return;
		}
		QVector<SearchHit> result;
		QString error;
		try {
			if (!StorageQueue::instance().waitForMount(std::chrono::milliseconds(1000))) {
				error = QStringLiteral("The private archive is not mounted.");
			} else {
				result = HybridSearch::instance().search(request->accountId, query, limit, peerFilter);
			}
		} catch (...) {
			error = QStringLiteral("Local search failed.");
		}
		Main([request, alive, result = std::move(result), error = std::move(error), done = std::move(done)]() mutable {
			if (Allowed(request, alive) && hasHost(request->accountId)
				&& !SparkSettings::streamerMode() && done) {
				done(std::move(result), std::move(error));
			}
		});
	});
	return request;
}

void Engine::indexIncoming(const MessageSnapshot &snapshot) {
	if (!running() || !snapshot.accountId || !snapshot.valid() || snapshot.msgId <= 0
		|| (snapshot.ttlPeriod > 0 && !SparkSettings::saveTtlExpiredMessages())
		|| snapshot.textPlain.trimmed().isEmpty() || SparkSettings::streamerMode()) {
		return;
	}
	FtsRecord record;
	record.accountId = snapshot.accountId;
	record.peerId = snapshot.peerId;
	record.msgId = snapshot.msgId;
	record.textPlain = snapshot.textPlain;
	record.topicRootId = snapshot.topicRootId;
	HybridSearch::instance().indexMessage(std::move(record), snapshot.topicRootId);
}

}
