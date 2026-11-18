// Spark Desktop - Module D.2: GGUF streaming inference through the llama.cpp
// C API. The model/context live on one dedicated Spark::AsyncQueue worker;
// llama_decode() is NEVER called from the Qt GUI thread. The hidden-visibility
// SHARED-module build (SPARK_HIDDEN_MODULE_LLAMA) exports a small C ABI so the
// two divergent ggml trees can coexist without duplicate ggml_* symbols.
#pragma once

#include "spark/spark_async.h"
#include "spark/spark_types.h"

#include <QtCore/QString>
#include <QtCore/QVector>

#include <rpl/event_stream.h>
#include <rpl/producer.h>

#include <functional>
#include <memory>

// SPARK_AI_EXPORT is shared by the llama and whisper hidden modules. Whichever
// header is included first defines it; the #ifndef keeps the two in sync.
// Only the module translation unit (SPARK_AI_MODULE_TU) exports; the app TU
// imports. On ELF/Mach-O the default visibility works in both directions.
#ifndef SPARK_AI_EXPORT
#  if defined(_WIN32) || defined(_MSC_VER)
#    if defined(SPARK_AI_MODULE_TU)
#      define SPARK_AI_EXPORT __declspec(dllexport)
#    else
#      define SPARK_AI_EXPORT __declspec(dllimport)
#    endif
#  else
#    define SPARK_AI_EXPORT __attribute__((visibility("default")))
#  endif
#endif

namespace Spark {

class LlamaEngine final {
public:
	static LlamaEngine &instance();

	// Loads (or hot-swaps) a GGUF model on the inference worker. Returns true
	// when llama_model_load_from_file() + llama_init_from_model() both succeed.
	[[nodiscard]] bool loadModel(const QString &path = QString());
	void unload();
	[[nodiscard]] bool ready() const;
	[[nodiscard]] QString loadedModelPath() const;

	// Runs the full token loop on the worker and returns the concatenated text.
	// `onToken` is invoked on the worker for each decoded piece; returning false
	// stops generation early. The caller only blocks on a std::future - no GGML
	// work ever executes on the calling (possibly GUI) thread.
	[[nodiscard]] QString generate(
		const QString &prompt,
		std::function<bool(QString)> onToken = {},
		int maxTokens = 512);

	// Reactive token stream. Tokens are delivered on the Qt main thread through
	// a queued invocation so rpl consumers stay on-main.
	[[nodiscard]] rpl::producer<QString> stream(
		const QString &prompt,
		int maxTokens = 512);

	// Instruction prompts consumed by Spark::Ai::Engine.
	[[nodiscard]] static QString buildChatPrompt(
		const QString &systemPrompt,
		const QString &userPrompt);
	[[nodiscard]] static QString buildTranslationPrompt(
		const QString &text,
		const QString &targetLanguage);
	[[nodiscard]] static QString buildRewritePrompt(
		const QString &text,
		const QString &tone);
	[[nodiscard]] static QString buildDigestPrompt(
		const QVector<MessageSnapshot> &unread,
		int maxMessages);

private:
	LlamaEngine();
	~LlamaEngine();
	LlamaEngine(const LlamaEngine &) = delete;
	LlamaEngine &operator=(const LlamaEngine &) = delete;

	struct Impl;
	std::unique_ptr<Impl> _impl;

	// Executed only on Impl::worker. Kept private so the whole backend stays
	// behind the pimpl and the header remains free of llama/ggml types.
	[[nodiscard]] QString runGenerate(
		const QString &prompt,
		const std::function<bool(QString)> &onToken,
		int maxTokens);
};

} // namespace Spark

#if defined(SPARK_HIDDEN_MODULE_LLAMA)
// ---------------------------------------------------------------------------
// C ABI exported by the hidden-visibility spark_llama_engine shared module.
// The main application (compiled with SPARK_HIDDEN_MODULE_LLAMA=1) calls these
// instead of linking a second ggml copy. All parameters are plain C types.
// ---------------------------------------------------------------------------
extern "C" {

// Generate `prompt` with `model`. Each UTF-8 token piece is delivered through
// on_token(userdata); pass nullptr to discard streaming. Returns 0 on success,
// a negative llama.cpp error code on failure, or 1 when the model is missing.
SPARK_AI_EXPORT int spark_ai_llama_generate(
	const char *model,
	const char *prompt,
	void (*on_token)(const char *, void *),
	void *userdata);

SPARK_AI_EXPORT int spark_ai_llama_load(const char *model);
SPARK_AI_EXPORT void spark_ai_llama_unload();
SPARK_AI_EXPORT int spark_ai_llama_ready();

// Module-local (no SparkSettings linkage) inference knobs, used because the
// SHARED module is built without spark_core's settings translation unit.
SPARK_AI_EXPORT void spark_ai_llama_set_params(int n_threads, int n_ctx);

} // extern "C"
#endif
