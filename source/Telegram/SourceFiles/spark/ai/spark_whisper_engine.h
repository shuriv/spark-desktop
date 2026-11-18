// Spark Desktop - Module D.2: whisper.cpp voice transcription plus an FFmpeg
// decoder that converts .ogg/Opus and .mp4 audio to 16 kHz mono float32 PCM.
// Model loading and whisper_full() run on one dedicated Spark::AsyncQueue
// worker; the Qt GUI thread never blocks inside GGML/FFmpeg decoding.
#pragma once

#include "spark/spark_async.h"
#include "spark/spark_types.h"

#include <QtCore/QByteArray>
#include <QtCore/QString>
#include <QtCore/QVector>

#include <functional>
#include <memory>

// Shared with spark_llama_engine.h: the module TU exports, the app TU imports.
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

class WhisperEngine final {
public:
	static WhisperEngine &instance();

	// Lazy-loads SparkSettings::whisperModelPath() on the worker when `path` is
	// empty. Returns true once whisper_init_from_file_with_params() succeeded.
	[[nodiscard]] bool loadModel(const QString &path = QString());
	void unload();
	[[nodiscard]] bool ready() const;
	[[nodiscard]] QString loadedModelPath() const;

	// Decode `path` (any container FFmpeg understands) to 16 kHz mono PCM and
	// transcribe. Both stages execute on the worker, off the GUI thread.
	[[nodiscard]] QString transcribeFile(const QString &path,
		std::function<bool()> cancelled = {});

	// Write in-memory audio bytes to a scoped temporary file and transcribe it
	// on the worker thread.
	[[nodiscard]] QString transcribeBytes(
		const QByteArray &audioBytes,
		const QString &extensionHint = QStringLiteral("ogg"),
		std::function<bool()> cancelled = {});

	// Transcribe an already-decoded 16 kHz mono float32 PCM buffer.
	[[nodiscard]] QString transcribePcm(const QVector<float> &pcm16kMono);

	// FFmpeg decode helper - public so the UI can show a waveform preview and
	// so the hidden-module C ABI can reuse it. Still runs off the GUI thread
	// when called through transcribeFile().
	[[nodiscard]] static QVector<float> decodeToPcm16kMono(const QString &path,
		std::function<bool()> cancelled = {});

private:
	WhisperEngine();
	~WhisperEngine();
	WhisperEngine(const WhisperEngine &) = delete;
	WhisperEngine &operator=(const WhisperEngine &) = delete;

	struct Impl;
	std::unique_ptr<Impl> _impl;

	[[nodiscard]] QString runTranscribePcm(
		const QVector<float> &pcm16kMono,
		const QString &modelPath,
		std::function<bool()> cancelled = {});
	[[nodiscard]] QString runTranscribeFile(
		const QString &path,
		const QString &modelPath,
		std::function<bool()> cancelled = {});
};

} // namespace Spark

#if defined(SPARK_HIDDEN_MODULE_WHISPER)
// ---------------------------------------------------------------------------
// C ABI exported by the hidden-visibility spark_whisper_engine shared module.
// ---------------------------------------------------------------------------
extern "C" {

// Transcribe a media file. The resulting UTF-8 text is delivered through
// on_text(userdata). Returns 0 on success, negative on decode/init failure.
SPARK_AI_EXPORT int spark_ai_whisper_transcribe_file(
	const char *model,
	const char *path,
	void (*on_text)(const char *, void *),
	void *userdata);

// Transcribe a raw 16 kHz mono float32 PCM buffer of `count` samples.
SPARK_AI_EXPORT int spark_ai_whisper_transcribe_pcm(
	const char *model,
	const float *pcm,
	int count,
	void (*on_text)(const char *, void *),
	void *userdata);

SPARK_AI_EXPORT int spark_ai_whisper_ready();
SPARK_AI_EXPORT void spark_ai_whisper_unload();

} // extern "C"
#endif
