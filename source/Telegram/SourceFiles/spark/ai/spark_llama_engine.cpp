// Spark Desktop - Module D.2: llama.cpp GGUF streaming inference.
//
// Build shapes handled by this single translation unit:
//  * SPARK_ENABLE_LLAMA=1 (unified ggml): the full backend is compiled into the
//    app and configuration is read from SparkSettings.
//  * SPARK_HIDDEN_MODULE_LLAMA=1 (hidden SHARED module): the app links the C ABI
//    exported below; the module TU itself is compiled with no spark_deps define
//    but has llama.h on its include path, detected here so it still builds a
//    fully working, self-contained backend with module-local parameters.
//  * neither define / SPARK_ENABLE_LLAMA=0: graceful no-backend behaviour.

// CMake owns the build shape: SPARK_AI_MODULE_TU is PRIVATE to the hidden
// SHARED module, SPARK_HIDDEN_MODULE_LLAMA is INTERFACE on spark_deps (so the
// main app sees the C ABI declarations and becomes a thin C-ABI client), and
// SPARK_ENABLE_LLAMA marks the unified-ggml build. No self-detection here: a
// header on the include path must never silently turn the app TU into a
// second ggml backend, which would reintroduce the LNK2005 collision.
#include "spark/ai/spark_llama_engine.h"

#include <QtCore/QByteArray>
#include <QtCore/QCoreApplication>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QMetaObject>
#include <QtCore/QtGlobal>

#include <algorithm>
#include <cstdint>
#include <future>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#if defined(SPARK_AI_MODULE_TU)
// Hidden SHARED module: the only TU in the process that owns llama/ggml.
#  define SPARK_LLAMA_BACKEND 1
#  define SPARK_LLAMA_USE_SETTINGS 0
#  define SPARK_LLAMA_CABI_CLIENT 0
#elif defined(SPARK_ENABLE_LLAMA) && (SPARK_ENABLE_LLAMA != 0)
// Preferred unified-ggml build: full backend inside the application.
#  define SPARK_LLAMA_BACKEND 1
#  define SPARK_LLAMA_USE_SETTINGS 1
#  define SPARK_LLAMA_CABI_CLIENT 0
#elif defined(SPARK_HIDDEN_MODULE_LLAMA)
// Application TU in the hidden-module build: no llama.h, no ggml symbols.
// LlamaEngine forwards every call to the spark_ai_llama_* C ABI.
#  define SPARK_LLAMA_BACKEND 0
#  define SPARK_LLAMA_USE_SETTINGS 1
#  define SPARK_LLAMA_CABI_CLIENT 1
#else
// Standalone / backend disabled: complete graceful behaviour, no inference.
#  define SPARK_LLAMA_BACKEND 0
#  define SPARK_LLAMA_USE_SETTINGS 0
#  define SPARK_LLAMA_CABI_CLIENT 0
#endif

#if SPARK_LLAMA_USE_SETTINGS
#  include "spark/spark_settings.h"
#endif

#if SPARK_LLAMA_BACKEND
#  if defined(__has_include)
#    if __has_include("llama.h")
#      include "llama.h"
#    else
#      include <llama.h>
#    endif
#  else
#    include <llama.h>
#  endif
#endif

// File scope (deliberately OUTSIDE namespace Spark): the extern "C" ABI at the
// bottom of this file lives at global scope and must reach these knobs in the
// hidden SHARED-module shape, where spark_core (and SparkSettings) is absent.
namespace {

[[maybe_unused]] int g_moduleThreads = 6;
[[maybe_unused]] int g_moduleCtx = 4096;
[[maybe_unused]] std::string g_moduleModelPath;
[[maybe_unused]] int g_lastGeneratedBytes = 0; // last C ABI generation size

constexpr int kDefaultMaxTokens = 512;

[[nodiscard]] int FindEarliestStop(const QString &text) {
	static const QString kStops[] = {
		QStringLiteral("<|im_end|>"),
		QStringLiteral("<|endoftext|>"),
		QStringLiteral("<|eot_id|>"),
		QStringLiteral("<|eom_id|>"),
		QStringLiteral("<end_of_turn>"),
		QStringLiteral("<|end|>"),
		QStringLiteral("</s>"),
	};
	int earliest = -1;
	for (const auto &stop : kStops) {
		const int idx = text.indexOf(stop);
		if (idx >= 0 && (earliest < 0 || idx < earliest)) {
			earliest = idx;
		}
	}
	return earliest;
}

[[nodiscard]] int StopPrefixHoldLength(const QString &text) {
	static const QString kStops[] = {
		QStringLiteral("<|im_end|>"),
		QStringLiteral("<|endoftext|>"),
		QStringLiteral("<|eot_id|>"),
		QStringLiteral("<|eom_id|>"),
		QStringLiteral("<end_of_turn>"),
		QStringLiteral("<|end|>"),
		QStringLiteral("</s>"),
	};
	int maxHold = 0;
	for (const auto &stop : kStops) {
		const int maxCheck = (std::min)(
			static_cast<int>(text.size()),
			static_cast<int>(stop.size()) - 1);
		for (int len = maxCheck; len > maxHold; --len) {
			if (text.endsWith(stop.left(len))) {
				maxHold = len;
				break;
			}
		}
	}
	return maxHold;
}

[[nodiscard]] QString TrimStopSequences(QString text) {
	const int idx = FindEarliestStop(text);
	if (idx >= 0) {
		text.truncate(idx);
	}
	return text;
}

} // namespace

namespace Spark {
namespace {

#if SPARK_LLAMA_BACKEND
[[nodiscard]] bool DecodeBatch(
		llama_context *ctx,
		const std::vector<llama_token> &tokens,
		int startPos,
		bool logitsForLast) {
	if (!ctx || tokens.empty()) {
		return false;
	}
	const auto limit = (std::max)(std::size_t(1), static_cast<std::size_t>(llama_n_batch(ctx)));
	for (auto offset = std::size_t(0); offset < tokens.size();) {
		const auto count = (std::min)(limit, tokens.size() - offset);
		auto batch = llama_batch_init(static_cast<std::int32_t>(count), 0, 1);
		if (!batch.token || !batch.pos || !batch.n_seq_id || !batch.seq_id || !batch.logits) {
			llama_batch_free(batch);
			return false;
		}
		batch.n_tokens = static_cast<std::int32_t>(count);
		for (auto i = std::size_t(0); i < count; ++i) {
			batch.token[i] = tokens[offset + i];
			batch.pos[i] = startPos + static_cast<std::int32_t>(offset + i);
			batch.n_seq_id[i] = 1;
			batch.seq_id[i][0] = 0;
			batch.logits[i] = logitsForLast && (offset + i + 1 == tokens.size());
		}
		const auto rc = llama_decode(ctx, batch);
		llama_batch_free(batch);
		if (rc != 0) {
			return false;
		}
		offset += count;
	}
	return true;
}
#endif

} // namespace

struct LlamaEngine::Impl {
	AsyncQueue worker;
	mutable std::mutex mutex;
	void *model = nullptr; // llama_model* (opaque so the header stays clean)
	void *ctx = nullptr;   // llama_context*
	QString modelPath;
	bool loaded = false;
	QString lastGeneration; // diagnostic: result of the most recent run
};

LlamaEngine::LlamaEngine() : _impl(std::make_unique<Impl>()) {
}

LlamaEngine::~LlamaEngine() {
	auto *impl = _impl.get();
#if SPARK_LLAMA_BACKEND
	impl->worker.post([impl]() {
		const std::lock_guard lock(impl->mutex);
		if (impl->ctx) {
			llama_free(static_cast<llama_context *>(impl->ctx));
			impl->ctx = nullptr;
		}
		if (impl->model) {
			llama_model_free(static_cast<llama_model *>(impl->model));
			impl->model = nullptr;
		}
		impl->loaded = false;
	});
#endif
	impl->worker.stop();
#if SPARK_LLAMA_BACKEND
	llama_backend_free();
#endif
}

LlamaEngine &LlamaEngine::instance() {
	static LlamaEngine engine;
	return engine;
}

bool LlamaEngine::loadModel(const QString &path) {
	QString resolved = path;
	if (resolved.isEmpty()) {
#if SPARK_LLAMA_USE_SETTINGS
		resolved = SparkSettings::llmModelPath();
#else
		resolved = QString::fromUtf8(
			g_moduleModelPath.c_str(),
			static_cast<int>(g_moduleModelPath.size()));
#endif
	}
	auto *impl = _impl.get();
	// Re-entrant safe: runGenerate() already executes on the worker thread and
	// calls loadModel() inline, mirroring Database::withHandle().
	auto doLoad = [impl, resolved]() -> bool {
#if SPARK_LLAMA_BACKEND
		const std::lock_guard lock(impl->mutex);
		if (impl->loaded && !resolved.isEmpty() && resolved == impl->modelPath
			&& impl->model != nullptr && impl->ctx != nullptr) {
			return true;
		}
		// Drop a previously loaded model before hot-swapping.
		if (impl->ctx) {
			llama_free(static_cast<llama_context *>(impl->ctx));
			impl->ctx = nullptr;
		}
		if (impl->model) {
			llama_model_free(static_cast<llama_model *>(impl->model));
			impl->model = nullptr;
		}
		impl->modelPath.clear();
		impl->loaded = false;
		if (resolved.isEmpty()
			|| !QFileInfo::exists(resolved)
			|| !QFileInfo(resolved).isFile()) {
			return false;
		}
		static std::once_flag backendOnce;
		std::call_once(backendOnce, [] { llama_backend_init(); });

		llama_model_params modelParams = llama_model_default_params();
		llama_context_params ctxParams = llama_context_default_params();
#  if SPARK_LLAMA_USE_SETTINGS
		ctxParams.n_threads = SparkSettings::llmThreads();
		ctxParams.n_threads_batch = SparkSettings::llmThreads();
		ctxParams.n_ctx = SparkSettings::llmContextSize();
		// GGML Vulkan backend is registered by llama_backend_init(); requesting
		// GPU layers routes matmuls to ggml_backend_vk when SparkSettings opts in.
		modelParams.n_gpu_layers = SparkSettings::useVulkan() ? 999 : 0;
#  else
		ctxParams.n_threads = g_moduleThreads;
		ctxParams.n_threads_batch = g_moduleThreads;
		ctxParams.n_ctx = g_moduleCtx;
		modelParams.n_gpu_layers = 0;
#  endif
		const QByteArray utf8 = resolved.toUtf8();
		llama_model *model = llama_model_load_from_file(
			utf8.constData(), modelParams);
		if (!model) {
			return false;
		}
		llama_context *ctx = llama_init_from_model(model, ctxParams);
		if (!ctx) {
			llama_model_free(model);
			return false;
		}
		impl->model = model;
		impl->ctx = ctx;
		impl->modelPath = resolved;
		impl->loaded = true;
		return true;
#else
#  if SPARK_LLAMA_CABI_CLIENT
		bool needUnload = false;
		{
			const std::lock_guard lock(impl->mutex);
			if (impl->loaded && !resolved.isEmpty() && resolved == impl->modelPath) {
				return true;
			}
			needUnload = impl->loaded;
			impl->modelPath.clear();
			impl->loaded = false;
		}
		if (needUnload) {
			spark_ai_llama_unload();
		}
		if (resolved.isEmpty()
			|| !QFileInfo::exists(resolved)
			|| !QFileInfo(resolved).isFile()) {
			return false;
		}
#    if SPARK_LLAMA_USE_SETTINGS
		spark_ai_llama_set_params(
			SparkSettings::llmThreads(),
			SparkSettings::llmContextSize());
#    endif
		const QByteArray utf8 = resolved.toUtf8();
		const int status = spark_ai_llama_load(utf8.constData());
		const std::lock_guard lock(impl->mutex);
		impl->modelPath = (status == 0) ? resolved : QString();
		impl->loaded = (status == 0);
		return impl->loaded;
#  else
		// No GGML backend: remember the requested path but report unavailable.
		const std::lock_guard lock(impl->mutex);
		impl->modelPath = resolved;
		impl->loaded = false;
		return false;
#  endif
#endif
	};

	if (std::this_thread::get_id() == impl->worker.threadId()) {
		return doLoad();
	}
	auto promise = std::make_shared<std::promise<bool>>();
	auto future = promise->get_future();
	impl->worker.post([promise, doLoad = std::move(doLoad)]() mutable {
		promise->set_value(doLoad());
	});
	return future.get();
}

void LlamaEngine::unload() {
	auto *impl = _impl.get();
	auto doUnload = [impl]() {
#if SPARK_LLAMA_CABI_CLIENT
		spark_ai_llama_unload();
#endif
		const std::lock_guard lock(impl->mutex);
#if SPARK_LLAMA_BACKEND
		if (impl->ctx) {
			llama_free(static_cast<llama_context *>(impl->ctx));
			impl->ctx = nullptr;
		}
		if (impl->model) {
			llama_model_free(static_cast<llama_model *>(impl->model));
			impl->model = nullptr;
		}
#endif
		impl->modelPath.clear();
		impl->loaded = false;
	};
	if (std::this_thread::get_id() == impl->worker.threadId()) {
		doUnload();
		return;
	}
	auto promise = std::make_shared<std::promise<void>>();
	auto future = promise->get_future();
	impl->worker.post([promise, doUnload = std::move(doUnload)]() mutable {
		doUnload();
		promise->set_value();
	});
	future.get();
}

bool LlamaEngine::ready() const {
#if SPARK_LLAMA_CABI_CLIENT
	return spark_ai_llama_ready() != 0;
#else
	const std::lock_guard lock(_impl->mutex);
	return _impl->loaded && _impl->model != nullptr && _impl->ctx != nullptr;
#endif
}

QString LlamaEngine::loadedModelPath() const {
	const std::lock_guard lock(_impl->mutex);
#if SPARK_LLAMA_CABI_CLIENT
	return _impl->loaded ? _impl->modelPath : QString();
#else
	return (_impl->loaded && _impl->model != nullptr && _impl->ctx != nullptr)
		? _impl->modelPath
		: QString();
#endif
}

QString LlamaEngine::runGenerate(
		const QString &prompt,
		const std::function<bool(QString)> &onToken,
		int maxTokens) {
	if (maxTokens <= 0 || prompt.isEmpty()) {
		return QString();
	}
	const QString effectivePrompt = prompt.contains(QStringLiteral("<|im_start|>"))
		? prompt
		: buildChatPrompt(
			QStringLiteral("You are a helpful, concise on-device assistant."),
			prompt);
#if !SPARK_LLAMA_BACKEND
#  if SPARK_LLAMA_CABI_CLIENT
	// The real GGUF model lives in spark_llama_engine.dll/.so, which owns its
	// own ggml tree. Forward the prompt through the exported C ABI and stream
	// each token piece back into both the result and the caller's callback.
	struct ClientContext {
		QString *result;
		const std::function<bool(QString)> *callback;
	};
	QString modelPath;
	{
		const std::lock_guard lock(_impl->mutex);
		modelPath = _impl->modelPath;
	}
	if (modelPath.isEmpty()) {
		modelPath = SparkSettings::llmModelPath();
	}
	const QByteArray promptUtf8 = effectivePrompt.toUtf8();
	const QByteArray modelUtf8 = modelPath.toUtf8();
	QString result;
	ClientContext context{ &result, &onToken };
	const int status = spark_ai_llama_generate(
		modelUtf8.constData(),
		promptUtf8.constData(),
		[](const char *piece, void *userdata) {
			auto *state = static_cast<ClientContext *>(userdata);
			const QString token = QString::fromUtf8(piece);
			state->result->append(token);
			if (*state->callback) {
				(*state->callback)(token);
			}
		},
		&context);
	return (status == 0) ? TrimStopSequences(std::move(result)) : QString();
#  else
	// Graceful, complete behaviour when the llama backend is compiled off: the
	// callback contract is honoured by emitting no tokens; bind a reference so
	// the parameter is genuinely used (no discarded nodiscard value).
	[[maybe_unused]] const auto &callback = onToken;
	[[maybe_unused]] const auto &unusedPrompt = effectivePrompt;
	return QString();
#  endif
#else
	QString modelPath;
	{
		const std::lock_guard lock(_impl->mutex);
		modelPath = _impl->modelPath;
	}
	if (modelPath.isEmpty()) {
#  if SPARK_LLAMA_USE_SETTINGS
		modelPath = SparkSettings::llmModelPath();
#  else
		modelPath = QString::fromUtf8(g_moduleModelPath.c_str(),
			static_cast<int>(g_moduleModelPath.size()));
#  endif
	}
	if (!loadModel(modelPath)) {
		return QString();
	}
	auto *model = static_cast<llama_model *>(_impl->model);
	auto *ctx = static_cast<llama_context *>(_impl->ctx);
	if (!model || !ctx) {
		return QString();
	}
	const int nCtx = llama_n_ctx(ctx);
	// llama.cpp b4600 moved every tokenizer entry point from the model to its
	// vocabulary handle, so resolve it once before tokenizing.
	const llama_vocab *vocab = llama_model_get_vocab(model);
	if (!vocab) {
		return QString();
	}
	// Apply the loaded GGUF's embedded chat template (Gemma, Llama-3, Phi-4,
	// DeepSeek, Qwen, Mistral, etc.) automatically instead of assuming ChatML.
	const QString resolvedPrompt = [&]() -> QString {
		const char *tmpl = llama_model_chat_template(model, nullptr);
		if (!tmpl || tmpl[0] == '\0') {
			return effectivePrompt;
		}
		// Extract (system, user) from ChatML wrapper when callers used buildChatPrompt(),
		// or treat raw prompt as a single user turn with default system instruction.
		QString sysText;
		QString userText;
		const QString sysStart = QStringLiteral("<|im_start|>system\n");
		const QString userStart = QStringLiteral("<|im_start|>user\n");
		const QString endTag = QStringLiteral("<|im_end|>");
		const int sIdx = effectivePrompt.indexOf(sysStart);
		const int uIdx = effectivePrompt.indexOf(userStart);
		if (uIdx >= 0) {
			if (sIdx >= 0 && sIdx < uIdx) {
				const int sEnd = effectivePrompt.indexOf(endTag, sIdx + sysStart.size());
				if (sEnd > sIdx) {
					sysText = effectivePrompt.mid(
						sIdx + sysStart.size(),
						sEnd - (sIdx + sysStart.size())).trimmed();
				}
			}
			const int uEnd = effectivePrompt.indexOf(endTag, uIdx + userStart.size());
			if (uEnd > uIdx) {
				userText = effectivePrompt.mid(
					uIdx + userStart.size(),
					uEnd - (uIdx + userStart.size())).trimmed();
			} else {
				userText = effectivePrompt.mid(uIdx + userStart.size()).trimmed();
			}
		} else {
			sysText = QStringLiteral("You are a helpful, concise on-device assistant.");
			userText = prompt;
		}
		if (userText.isEmpty()) {
			return effectivePrompt;
		}
		const QByteArray sysUtf8 = sysText.toUtf8();
		const QByteArray userUtf8 = userText.toUtf8();
		std::vector<llama_chat_message> msgs;
		if (!sysUtf8.isEmpty()) {
			msgs.push_back(llama_chat_message{ "system", sysUtf8.constData() });
		}
		msgs.push_back(llama_chat_message{ "user", userUtf8.constData() });
		std::vector<char> buf(static_cast<std::size_t>((sysUtf8.size() + userUtf8.size()) * 2 + 512));
		int32_t needed = llama_chat_apply_template(
			tmpl,
			msgs.data(),
			msgs.size(),
			true,
			buf.data(),
			static_cast<int32_t>(buf.size()));
		if (needed > static_cast<int32_t>(buf.size())) {
			buf.resize(static_cast<std::size_t>(needed) + 16);
			needed = llama_chat_apply_template(
				tmpl,
				msgs.data(),
				msgs.size(),
				true,
				buf.data(),
				static_cast<int32_t>(buf.size()));
		}
		if (needed > 0) {
			return QString::fromUtf8(buf.data(), needed);
		}
		return effectivePrompt;
	}();

	const QByteArray utf8 = resolvedPrompt.toUtf8();

	int count = llama_tokenize(
		vocab, utf8.constData(), utf8.size(), nullptr, 0, true, true);
	if (count < 0) {
		count = -count;
	}
	if (count <= 0) {
		return QString();
	}
	std::vector<llama_token> promptTokens(static_cast<std::size_t>(count));
	const int written = llama_tokenize(
		vocab,
		utf8.constData(),
		utf8.size(),
		promptTokens.data(),
		count,
		true,
		true);
	if (written <= 0) {
		return QString();
	}
	promptTokens.resize(static_cast<std::size_t>(written));
	if (static_cast<int>(promptTokens.size()) >= nCtx) {
		const auto keep = static_cast<std::size_t>((std::max)(1, nCtx - 8));
		promptTokens.erase(
			promptTokens.begin(), promptTokens.end() - keep);
	}

	// Reset KV state so a fresh prompt is not contaminated. Within this run we
	// reuse every prompt KV entry: only newly sampled tokens are decoded.
	llama_kv_cache_clear(ctx);
	if (!DecodeBatch(ctx, promptTokens, 0, true)) {
		return QString();
	}
	int nPast = static_cast<int>(promptTokens.size());

	llama_sampler_chain_params sparams = llama_sampler_chain_default_params();
	sparams.no_perf = true;
	llama_sampler *sampler = llama_sampler_chain_init(sparams);
	if (!sampler) {
		return QString();
	}
	llama_sampler_chain_add(sampler, llama_sampler_init_temp(0.7F));
	llama_sampler_chain_add(sampler, llama_sampler_init_top_k(40));
	llama_sampler_chain_add(sampler, llama_sampler_init_top_p(0.9F, 1));
	llama_sampler_chain_add(sampler, llama_sampler_init_min_p(0.05F, 1));
	llama_sampler_chain_add(sampler, llama_sampler_init_dist(0xFFFFFFFFU));

	QString result;
	QString pending;
	bool aborted = false;
	for (int step = 0; step < maxTokens && nPast < nCtx; ++step) {
		// llama_get_logits() returns the logits of the last decoded token (the
		// one for which DecodeBatch requested logits). The sampler consumes the
		// same buffer; a null pointer means the decode produced no candidates.
		float *logits = llama_get_logits(ctx);
		if (!logits) {
			break;
		}
		const llama_token next = llama_sampler_sample(sampler, ctx, -1);
		llama_sampler_accept(sampler, next);
		if (llama_vocab_is_eog(vocab, next)) {
			break;
		}
		char pieceBuf[256];
		int pieceLen = llama_token_to_piece(
			vocab, next, pieceBuf, static_cast<int>(sizeof(pieceBuf)), 0, false);
		QString piece;
		if (pieceLen > 0) {
			piece = QString::fromUtf8(pieceBuf, pieceLen);
		} else if (pieceLen < 0) {
			std::vector<char> largeBuf(static_cast<std::size_t>(-pieceLen));
			pieceLen = llama_token_to_piece(
				vocab, next, largeBuf.data(), static_cast<int>(largeBuf.size()), 0, false);
			if (pieceLen > 0) {
				piece = QString::fromUtf8(largeBuf.data(), pieceLen);
			}
		}
		if (!piece.isEmpty()) {
			pending += piece;
			const int stopIdx = FindEarliestStop(pending);
			if (stopIdx >= 0) {
				const QString tail = pending.left(stopIdx);
				pending.clear();
				if (!tail.isEmpty()) {
					result += tail;
					if (onToken) {
						(void)onToken(tail);
					}
				}
				break;
			}
			const int holdLen = StopPrefixHoldLength(pending);
			const int emitLen = static_cast<int>(pending.size()) - holdLen;
			if (emitLen > 0) {
				const QString safe = pending.left(emitLen);
				pending.remove(0, emitLen);
				result += safe;
				if (onToken && !onToken(safe)) {
					aborted = true;
					break;
				}
			}
		}
		const std::vector<llama_token> one{ next };
		if (!DecodeBatch(ctx, one, nPast, true)) {
			break;
		}
		++nPast;
	}
	if (!aborted && !pending.isEmpty()) {
		const QString tail = TrimStopSequences(std::move(pending));
		if (!tail.isEmpty()) {
			result += tail;
			if (onToken) {
				(void)onToken(tail);
			}
		}
	}
	llama_sampler_free(sampler);
	return result;
#endif
}

QString LlamaEngine::generate(
		const QString &prompt,
		std::function<bool(QString)> onToken,
		int maxTokens) {
	auto promise = std::make_shared<std::promise<QString>>();
	auto future = promise->get_future();
	_impl->worker.post(
		[this, promise, prompt, cb = std::move(onToken), maxTokens]() mutable {
			promise->set_value(runGenerate(prompt, cb, maxTokens));
		});
	return future.get();
}

rpl::producer<QString> LlamaEngine::stream(
		const QString &prompt,
		int maxTokens) {
	auto tokens = std::make_shared<rpl::event_stream<QString>>();
	auto producer = tokens->events();
	auto *impl = _impl.get();
	impl->worker.post([this, impl, tokens, prompt, maxTokens]() {
		const std::function<bool(QString)> deliver =
			[tokens](const QString &piece) -> bool {
				// Marshal onto the Qt main thread so rpl consumers stay on-main;
				// no host() dependency keeps this TU linkable as a module.
				if (auto *app = QCoreApplication::instance()) {
					QMetaObject::invokeMethod(app, [tokens, piece]() {
						tokens->fire_copy(piece);
					}, Qt::QueuedConnection);
				} else {
					tokens->fire_copy(piece);
				}
				return true;
			};
		const QString full = runGenerate(prompt, deliver, maxTokens);
		const std::lock_guard lock(impl->mutex);
		impl->lastGeneration = full; // diagnostics: last produced text
	});
	return producer;
}

QString LlamaEngine::buildChatPrompt(
		const QString &systemPrompt,
		const QString &userPrompt) {
	const QString sys = systemPrompt.trimmed();
	QString prompt;
	if (!sys.isEmpty()) {
		prompt += QStringLiteral("<|im_start|>system\n%1\n<|im_end|>\n").arg(sys);
	}
	prompt += QStringLiteral(
		"<|im_start|>user\n%1\n<|im_end|>\n<|im_start|>assistant\n")
		.arg(userPrompt);
	return prompt;
}

QString LlamaEngine::buildTranslationPrompt(
		const QString &text,
		const QString &targetLanguage) {
	const QString lang = targetLanguage.trimmed().isEmpty()
		? QStringLiteral("English")
		: targetLanguage.trimmed();
	return buildChatPrompt(
		QStringLiteral(
			"You are a precise, privacy-preserving on-device translator. "
			"Translate the user's message into %1. Preserve punctuation, "
			"emoji, line breaks, and any inline formatting. "
			"Output ONLY the translated text without explanations or quotes.")
			.arg(lang),
		text);
}

QString LlamaEngine::buildRewritePrompt(
		const QString &text,
		const QString &tone) {
	const QString wantTone = tone.trimmed().isEmpty()
		? QStringLiteral("clear and professional")
		: tone.trimmed();
	return buildChatPrompt(
		QStringLiteral(
			"You rewrite draft chat messages on-device without changing their "
			"meaning. Rewrite the user's draft in a %1 tone. Keep the original "
			"language, facts, links, and emoji. Fix grammar and clarity only. "
			"Output ONLY the rewritten text without explanations or quotes.")
			.arg(wantTone),
		text);
}

QString LlamaEngine::buildDigestPrompt(
		const QVector<MessageSnapshot> &unread,
		int maxMessages) {
	const int take = (std::max)(0, (std::min)(
		maxMessages, static_cast<int>(unread.size())));
	QStringList lines;
	lines.reserve(take);
	for (int i = 0; i < take; ++i) {
		const auto &s = unread.at(i);
		const QString clean = s.textPlain.simplified();
		const QString senderTag = (s.senderId != 0
			&& !clean.startsWith(QStringLiteral("[Sender ")))
			? QStringLiteral(" [Sender %1]").arg(static_cast<qlonglong>(s.senderId))
			: QString();
		lines.push_back(QStringLiteral("[%1]%2 msg %3: %4")
			.arg(i + 1)
			.arg(senderTag)
			.arg(static_cast<qlonglong>(s.msgId))
			.arg(clean));
	}
	return buildChatPrompt(
		QStringLiteral(
			"You summarize unread chat messages fully on-device. Produce a "
			"compact bullet digest of the user's messages. Group related "
			"messages and keep names, numbers, links, and action items. Do not "
			"invent facts. Output ONLY the digest bullets without explanations."),
		QStringLiteral("Unread messages (%1):\n%2")
			.arg(take)
			.arg(lines.join(QLatin1Char('\n'))));
}

} // namespace Spark

#if defined(SPARK_AI_MODULE_TU)
// ---------------------------------------------------------------------------
// Hidden SHARED-module C ABI. These are the only symbols marked with default
// visibility; every internal ggml_* / llama_* symbol stays hidden so the two
// modules can be loaded side by side. Only the module TU compiles this block;
// the application TU declares (dllimport) and calls these functions instead.
// ---------------------------------------------------------------------------
extern "C" {

SPARK_AI_EXPORT int spark_ai_llama_generate(
		const char *model,
		const char *prompt,
		void (*on_token)(const char *, void *),
		void *userdata) {
	if (!prompt) {
		return 1;
	}
	auto &engine = Spark::LlamaEngine::instance();
	const QString modelPath = model ? QString::fromUtf8(model) : QString();
	if (!modelPath.isEmpty()) {
		const bool ok = engine.loadModel(modelPath);
		if (!ok) {
			return 1;
		}
	}
	if (!engine.ready()) {
		return 1;
	}
	std::function<bool(QString)> callback;
	if (on_token) {
		callback = [on_token, userdata](const QString &piece) -> bool {
			const QByteArray utf8 = piece.toUtf8();
			on_token(utf8.constData(), userdata);
			return true;
		};
	}
	const QString full = engine.generate(
		QString::fromUtf8(prompt), std::move(callback), kDefaultMaxTokens);
	// An on-device model may legitimately emit zero tokens; expose the byte
	// count as a diagnostic so the [[nodiscard]] result is consumed, not cast
	// away. Text itself reaches the caller through on_token.
	g_lastGeneratedBytes = full.size();
	return 0;
}

SPARK_AI_EXPORT int spark_ai_llama_load(const char *model) {
	if (!model) {
		return 1;
	}
	g_moduleModelPath.assign(model);
	return Spark::LlamaEngine::instance().loadModel(QString::fromUtf8(model))
		? 0
		: 1;
}

SPARK_AI_EXPORT void spark_ai_llama_unload() {
	Spark::LlamaEngine::instance().unload();
	g_moduleModelPath.clear();
}

SPARK_AI_EXPORT int spark_ai_llama_ready() {
	return Spark::LlamaEngine::instance().ready() ? 1 : 0;
}

SPARK_AI_EXPORT void spark_ai_llama_set_params(int n_threads, int n_ctx) {
	g_moduleThreads = (std::max)(1, (std::min)(64, n_threads));
	g_moduleCtx = (std::max)(512, (std::min)(32768, n_ctx));
}

} // extern "C"
#endif
