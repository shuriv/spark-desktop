// Spark Desktop - Module D.2: whisper.cpp transcription + FFmpeg PCM decode.
//
// Build shapes (mirrors spark_llama_engine.cpp):
//  * SPARK_ENABLE_WHISPER=1 (unified ggml): full backend in the app, model path
//    from SparkSettings::whisperModelPath().
//  * SPARK_AI_MODULE_TU: hidden SHARED module, the only TU owning whisper/ggml;
//    it exports the spark_ai_whisper_* C ABI with hidden internal symbols.
//  * SPARK_HIDDEN_MODULE_WHISPER in the app TU: no whisper.h, no ggml symbols;
//    WhisperEngine forwards to that C ABI.
//  * neither / SPARK_ENABLE_WHISPER=0: graceful no-backend behaviour.
// FFmpeg decode is additionally gated on SPARK_HAS_FFMPEG.
//
// CMake owns the shape. No __has_include self-detection: finding whisper.h on
// the include path must never turn the app TU into a second ggml backend.
#include "spark/ai/spark_whisper_engine.h"

#include <QtCore/QByteArray>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QString>
#include <QtCore/QStringList>
#include <QtCore/QVector>

#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <future>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#if defined(SPARK_AI_MODULE_TU)
// Hidden SHARED module: the only TU in the process that owns whisper/ggml.
#  define SPARK_WHISPER_BACKEND 1
#  define SPARK_WHISPER_USE_SETTINGS 0
#  define SPARK_WHISPER_CABI_CLIENT 0
#elif defined(SPARK_ENABLE_WHISPER) && (SPARK_ENABLE_WHISPER != 0)
// Preferred unified-ggml build: full backend inside the application.
#  define SPARK_WHISPER_BACKEND 1
#  define SPARK_WHISPER_USE_SETTINGS 1
#  define SPARK_WHISPER_CABI_CLIENT 0
#elif defined(SPARK_HIDDEN_MODULE_WHISPER)
// Application TU in the hidden-module build: decode PCM locally with FFmpeg,
// then hand it to spark_ai_whisper_transcribe_pcm() in the SHARED module.
#  define SPARK_WHISPER_BACKEND 0
#  define SPARK_WHISPER_USE_SETTINGS 1
#  define SPARK_WHISPER_CABI_CLIENT 1
#else
// Standalone / backend disabled: complete graceful behaviour, no inference.
#  define SPARK_WHISPER_BACKEND 0
#  define SPARK_WHISPER_USE_SETTINGS 0
#  define SPARK_WHISPER_CABI_CLIENT 0
#endif

// The hidden SHARED-module TU does not link spark_deps (so it misses the
// SPARK_HAS_FFMPEG compile definition); detect the FFmpeg headers directly.
#if !defined(SPARK_HAS_FFMPEG)
#  if defined(__has_include)
#    if __has_include(<libavformat/avformat.h>) \
        && __has_include(<libswresample/swresample.h>)
#      define SPARK_HAS_FFMPEG 1
#    endif
#  endif
#endif

#if defined(SPARK_HAS_FFMPEG) && (SPARK_HAS_FFMPEG != 0)
#  define SPARK_WHISPER_HAS_FFMPEG 1
#else
#  define SPARK_WHISPER_HAS_FFMPEG 0
#endif

#if SPARK_WHISPER_USE_SETTINGS
#  include "spark/spark_settings.h"
#endif

#if SPARK_WHISPER_BACKEND
#  if defined(__has_include)
#    if __has_include("whisper.h")
#      include "whisper.h"
#    else
#      include <whisper.h>
#    endif
#  else
#    include <whisper.h>
#  endif
#endif

#if SPARK_WHISPER_HAS_FFMPEG
extern "C" {
#  include <libavcodec/avcodec.h>
#  include <libavformat/avformat.h>
#  include <libavformat/avio.h>
#  include <libavutil/avutil.h>
#  include <libavutil/channel_layout.h>
#  include <libavutil/mem.h>
#  include <libavutil/opt.h>
#  include <libavutil/samplefmt.h>
#  include <libswresample/swresample.h>
}
#endif

// Global scope (outside namespace Spark) so the extern "C" ABI at the bottom
// can reach it in the hidden SHARED-module shape.
namespace {

[[maybe_unused]] int g_moduleThreads = 6;
[[maybe_unused]] std::string g_moduleModelPath;
[[maybe_unused]] int g_lastTranscribedBytes = 0; // last C ABI result size

constexpr int kTargetSampleRate = 16000; // whisper.cpp WHISPER_SAMPLE_RATE

} // namespace

namespace Spark {
namespace {

#if SPARK_WHISPER_HAS_FFMPEG
struct MemReader {
	const QByteArray &data;
	qint64 pos = 0;
};

int MemRead(void *opaque, uint8_t *buf, int bufSize) {
	auto *reader = static_cast<MemReader *>(opaque);
	if (!reader || !buf || bufSize <= 0 || reader->pos >= reader->data.size()) {
		return AVERROR_EOF;
	}
	const qint64 remaining = reader->data.size() - reader->pos;
	const int toCopy = static_cast<int>((std::min)(
		static_cast<qint64>(bufSize), remaining));
	std::memcpy(buf, reader->data.constData() + reader->pos,
		static_cast<std::size_t>(toCopy));
	reader->pos += toCopy;
	return toCopy;
}

int64_t MemSeek(void *opaque, int64_t offset, int whence) {
	auto *reader = static_cast<MemReader *>(opaque);
	if (!reader) {
		return AVERROR(EINVAL);
	}
	if (whence == AVSEEK_SIZE) {
		return reader->data.size();
	}
	qint64 newPos = -1;
	switch (whence & ~AVSEEK_FORCE) {
	case SEEK_SET:
		newPos = offset;
		break;
	case SEEK_CUR:
		newPos = reader->pos + offset;
		break;
	case SEEK_END:
		newPos = reader->data.size() + offset;
		break;
	default:
		return AVERROR(EINVAL);
	}
	if (newPos < 0 || newPos > reader->data.size()) {
		return AVERROR(EINVAL);
	}
	reader->pos = newPos;
	return newPos;
}

// Convert one decoded frame (or flush the resampler with in == nullptr) into
// 16 kHz mono float32 samples appended to `pcm`. swr_get_out_samples() gives a
// safe upper bound for the output buffer. The input parameter matches
// swr_convert()'s own `const uint8_t *const *`, which AVFrame::extended_data
// converts to directly - a `const uint8_t **` would require an illegal
// qualification conversion.
void ConvertAndAppend(
		SwrContext *swr,
		const uint8_t *const *in,
		int inSamples,
		QVector<float> &pcm) {
	const int capacity = swr_get_out_samples(swr, inSamples);
	if (capacity <= 0) {
		return;
	}
	std::vector<float> buffer(static_cast<std::size_t>(capacity), 0.0F);
	uint8_t *outPtr = reinterpret_cast<uint8_t *>(buffer.data());
	const int produced = swr_convert(
		swr, &outPtr, capacity, in, inSamples);
	if (produced <= 0) {
		return;
	}
	const int base = pcm.size();
	pcm.resize(base + produced);
	std::copy_n(buffer.begin(), produced, pcm.begin() + base);
}

QVector<float> DecodeFormatToPcm16kMono(
		AVFormatContext *format,
		const std::function<bool()> &cancelled) {
	QVector<float> pcm;
	if (!format || (cancelled && cancelled())) {
		return pcm;
	}
	if (avformat_find_stream_info(format, nullptr) < 0) {
		return pcm;
	}
	const int streamIndex = av_find_best_stream(
		format, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);
	if (streamIndex < 0) {
		return pcm;
	}
	AVStream *stream = format->streams[streamIndex];
	const AVCodec *codec = avcodec_find_decoder(stream->codecpar->codec_id);
	if (!codec) {
		return pcm;
	}
	AVCodecContext *codecCtx = avcodec_alloc_context3(codec);
	if (!codecCtx) {
		return pcm;
	}
	if (avcodec_parameters_to_context(codecCtx, stream->codecpar) < 0) {
		avcodec_free_context(&codecCtx);
		return pcm;
	}
	// Older demuxers may leave ch_layout empty; reconstruct a default layout
	// from the stream parameters (avcodec_parameters_to_context usually fills
	// it). Avoid the deprecated AVCodecContext::channels member entirely.
	if (codecCtx->ch_layout.nb_channels == 0) {
		const int fallbackChannels =
			stream->codecpar->ch_layout.nb_channels > 0
				? stream->codecpar->ch_layout.nb_channels
				: 2;
		av_channel_layout_default(&codecCtx->ch_layout, fallbackChannels);
	}
	if (codecCtx->sample_rate <= 0) {
		avcodec_free_context(&codecCtx);
		return pcm;
	}
	if (avcodec_open2(codecCtx, codec, nullptr) < 0) {
		avcodec_free_context(&codecCtx);
		return pcm;
	}

	SwrContext *swr = nullptr;
	AVChannelLayout outLayout = AV_CHANNEL_LAYOUT_MONO;
	const int setup = swr_alloc_set_opts2(
		&swr,
		&outLayout, AV_SAMPLE_FMT_FLT, kTargetSampleRate,
		&codecCtx->ch_layout, codecCtx->sample_fmt, codecCtx->sample_rate,
		0, nullptr);
	if (setup < 0 || !swr || swr_init(swr) < 0) {
		if (swr) {
			swr_free(&swr);
		}
		avcodec_free_context(&codecCtx);
		return pcm;
	}

	AVPacket *packet = av_packet_alloc();
	AVFrame *frame = av_frame_alloc();
	if (packet && frame) {
		while ((!cancelled || !cancelled()) && pcm.size() < 16000 * 600
			&& av_read_frame(format, packet) >= 0) {
			if (packet->stream_index == streamIndex
				&& avcodec_send_packet(codecCtx, packet) == 0) {
				while (avcodec_receive_frame(codecCtx, frame) == 0) {
					ConvertAndAppend(
						swr,
						frame->extended_data,
						frame->nb_samples,
						pcm);
					av_frame_unref(frame);
				}
			}
			av_packet_unref(packet);
		}
		// Flush the decoder and then the resampler's buffered tail.
		avcodec_send_packet(codecCtx, nullptr);
		while (avcodec_receive_frame(codecCtx, frame) == 0) {
			ConvertAndAppend(
				swr,
				frame->extended_data,
				frame->nb_samples,
				pcm);
			av_frame_unref(frame);
		}
		ConvertAndAppend(swr, nullptr, 0, pcm);
	}
	if (frame) {
		av_frame_free(&frame);
	}
	if (packet) {
		av_packet_free(&packet);
	}
	swr_free(&swr);
	avcodec_free_context(&codecCtx);
	if (cancelled && cancelled()) {
		pcm.clear();
	}
	return pcm;
}

QVector<float> DecodeBytesToPcm16kMono(
		const QByteArray &audioBytes,
		const std::function<bool()> &cancelled) {
	QVector<float> pcm;
	if (audioBytes.isEmpty() || (cancelled && cancelled())) {
		return pcm;
	}
	constexpr int kIoBufSize = 32768;
	auto *ioBuf = static_cast<unsigned char *>(av_malloc(kIoBufSize));
	if (!ioBuf) {
		return pcm;
	}
	MemReader reader{ audioBytes, 0 };
	AVIOContext *avio = avio_alloc_context(
		ioBuf,
		kIoBufSize,
		0,
		&reader,
		&MemRead,
		nullptr,
		&MemSeek);
	if (!avio) {
		av_free(ioBuf);
		return pcm;
	}
	AVFormatContext *format = avformat_alloc_context();
	if (!format) {
		av_freep(&avio->buffer);
		avio_context_free(&avio);
		return pcm;
	}
	format->pb = avio;
	format->flags |= AVFMT_FLAG_CUSTOM_IO;
	if (avformat_open_input(&format, nullptr, nullptr, nullptr) < 0) {
		// avformat_open_input frees `format` on failure.
		av_freep(&avio->buffer);
		avio_context_free(&avio);
		return pcm;
	}
	pcm = DecodeFormatToPcm16kMono(format, cancelled);
	avformat_close_input(&format);
	if (avio) {
		av_freep(&avio->buffer);
		avio_context_free(&avio);
	}
	return pcm;
}
#endif

} // namespace

struct WhisperEngine::Impl {
	AsyncQueue worker;
	mutable std::mutex mutex;
	void *ctx = nullptr; // whisper_context* (opaque for a clean header)
	QString modelPath;
	bool loaded = false;
};

WhisperEngine::WhisperEngine() : _impl(std::make_unique<Impl>()) {
}

WhisperEngine::~WhisperEngine() {
	auto *impl = _impl.get();
#if SPARK_WHISPER_BACKEND
	impl->worker.post([impl]() {
		const std::lock_guard lock(impl->mutex);
		if (impl->ctx) {
			whisper_free(static_cast<whisper_context *>(impl->ctx));
			impl->ctx = nullptr;
		}
		impl->loaded = false;
	});
#endif
	impl->worker.stop();
}

WhisperEngine &WhisperEngine::instance() {
	static WhisperEngine engine;
	return engine;
}

bool WhisperEngine::loadModel(const QString &path) {
	// Resolve the configured default when the caller passes an empty path.
	QString resolved = path;
	if (resolved.isEmpty()) {
#if SPARK_WHISPER_USE_SETTINGS
		resolved = SparkSettings::whisperModelPath();
#else
		resolved = QString::fromUtf8(
			g_moduleModelPath.c_str(),
			static_cast<int>(g_moduleModelPath.size()));
#endif
	}
	auto *impl = _impl.get();
	// Re-entrant safe: runTranscribePcm() executes on the worker and calls
	// loadModel() inline, exactly like Database::withHandle().
	auto doLoad = [impl, resolved]() -> bool {
#if SPARK_WHISPER_BACKEND
		const std::lock_guard lock(impl->mutex);
		if (impl->loaded && !resolved.isEmpty()
			&& resolved == impl->modelPath) {
			return true;
		}
		if (impl->ctx) {
			whisper_free(static_cast<whisper_context *>(impl->ctx));
			impl->ctx = nullptr;
		}
		impl->modelPath.clear();
		impl->loaded = false;
		if (resolved.isEmpty()
			|| !QFileInfo::exists(resolved)
			|| !QFileInfo(resolved).isFile()) {
			return false;
		}
		whisper_context_params cparams = whisper_context_default_params();
#if SPARK_WHISPER_USE_SETTINGS
		cparams.use_gpu = SparkSettings::useVulkan();
#else
		cparams.use_gpu = false;
#endif
		const QByteArray utf8 = resolved.toUtf8();
		whisper_context *ctx = whisper_init_from_file_with_params(
			utf8.constData(), cparams);
		if (!ctx && cparams.use_gpu) {
			cparams.use_gpu = false;
			ctx = whisper_init_from_file_with_params(
				utf8.constData(), cparams);
		}
		if (!ctx) {
			return false;
		}
		impl->ctx = ctx;
		impl->modelPath = resolved;
		impl->loaded = true;
		return true;
#else
#  if SPARK_WHISPER_CABI_CLIENT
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
			spark_ai_whisper_unload();
		}
		if (resolved.isEmpty()
			|| !QFileInfo::exists(resolved)
			|| !QFileInfo(resolved).isFile()) {
			return false;
		}
		// The SHARED module lazy-loads the model on the first transcription.
		const std::lock_guard lock(impl->mutex);
		impl->modelPath = resolved;
		impl->loaded = true;
		return true;
#  else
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

void WhisperEngine::unload() {
	auto *impl = _impl.get();
	auto doUnload = [impl]() {
#if SPARK_WHISPER_CABI_CLIENT
		spark_ai_whisper_unload();
#endif
		const std::lock_guard lock(impl->mutex);
#if SPARK_WHISPER_BACKEND
		if (impl->ctx) {
			whisper_free(static_cast<whisper_context *>(impl->ctx));
			impl->ctx = nullptr;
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

bool WhisperEngine::ready() const {
#if SPARK_WHISPER_CABI_CLIENT
	return spark_ai_whisper_ready() != 0;
#else
	const std::lock_guard lock(_impl->mutex);
	return _impl->loaded && _impl->ctx != nullptr;
#endif
}

QString WhisperEngine::loadedModelPath() const {
	const std::lock_guard lock(_impl->mutex);
#if SPARK_WHISPER_CABI_CLIENT
	return _impl->loaded ? _impl->modelPath : QString();
#else
	return (_impl->loaded && _impl->ctx != nullptr)
		? _impl->modelPath
		: QString();
#endif
}

QString WhisperEngine::runTranscribePcm(
		const QVector<float> &pcm16kMono,
		const QString &modelPath,
		std::function<bool()> cancelled) {
	if (pcm16kMono.isEmpty() || pcm16kMono.size() > 16000 * 600
		|| (cancelled && cancelled())) {
		return QString();
	}
#if !SPARK_WHISPER_BACKEND
#  if SPARK_WHISPER_CABI_CLIENT
	// The GGML model lives in spark_whisper_engine.dll/.so. Only FFmpeg PCM
	// decoding happens in this TU; inference is forwarded over the C ABI.
	const QString resolved = modelPath.isEmpty()
		? SparkSettings::whisperModelPath()
		: modelPath;
	const QByteArray modelUtf8 = resolved.toUtf8();
	struct ClientContext {
		QString result;
	};
	ClientContext context;
	const int status = spark_ai_whisper_transcribe_pcm(
		modelUtf8.constData(),
		pcm16kMono.constData(),
		static_cast<int>(pcm16kMono.size()),
		[](const char *text, void *userdata) {
			static_cast<ClientContext *>(userdata)->result
				.append(QString::fromUtf8(text));
		},
		&context);
	return (status == 0) ? context.result.trimmed() : QString();
#  else
	[[maybe_unused]] const QString &requestedModel = modelPath;
	return QString();
#  endif
#else
	if (!loadModel(modelPath)) {
		return QString();
	}
	auto *ctx = static_cast<whisper_context *>(_impl->ctx);
	if (!ctx) {
		return QString();
	}
	whisper_full_params params =
		whisper_full_default_params(WHISPER_SAMPLING_GREEDY);
	params.print_realtime = false;
	params.print_progress = false;
	params.print_timestamps = false;
	params.print_special = false;
	params.translate = false;
	params.no_context = true;
	params.single_segment = false;
	params.language = "auto";
	params.abort_callback = [](void *context) {
		const auto &check = *static_cast<std::function<bool()> *>(context);
		return check && check();
	};
	params.abort_callback_user_data = &cancelled;
#if SPARK_WHISPER_USE_SETTINGS
	params.n_threads = (std::max)(1, SparkSettings::llmThreads());
#else
	params.n_threads = (std::max)(1, g_moduleThreads);
#endif
	if (whisper_full(
			ctx,
			params,
			pcm16kMono.constData(),
			static_cast<int>(pcm16kMono.size())) != 0) {
		return QString();
	}
	const int segments = whisper_full_n_segments(ctx);
	const bool includeTimestamps = (segments >= 2)
		|| (pcm16kMono.size() > kTargetSampleRate * 15);
	if (includeTimestamps) {
		QStringList lines;
		lines.reserve(segments);
		for (int i = 0; i < segments; ++i) {
			const char *text = whisper_full_get_segment_text(ctx, i);
			if (!text) {
				continue;
			}
			const QString segText = QString::fromUtf8(text).trimmed();
			if (segText.isEmpty()) {
				continue;
			}
			const qint64 t0Ms = (std::max)(
				qint64(0),
				static_cast<qint64>(whisper_full_get_segment_t0(ctx, i)) * 10);
			const qint64 totalSec = t0Ms / 1000;
			const qint64 mins = totalSec / 60;
			const qint64 secs = totalSec % 60;
			lines.push_back(QStringLiteral("[%1:%2] %3")
				.arg(mins, 2, 10, QLatin1Char('0'))
				.arg(secs, 2, 10, QLatin1Char('0'))
				.arg(segText));
		}
		return lines.join(QLatin1Char('\n')).trimmed();
	}
	QString result;
	for (int i = 0; i < segments; ++i) {
		const char *text = whisper_full_get_segment_text(ctx, i);
		if (text) {
			result += QString::fromUtf8(text);
		}
	}
	return result.trimmed();
#endif
}

QString WhisperEngine::runTranscribeFile(
		const QString &path,
		const QString &modelPath,
		std::function<bool()> cancelled) {
	if (cancelled && cancelled()) {
		return {};
	}
	const auto pcm = WhisperEngine::decodeToPcm16kMono(path, cancelled);
	return runTranscribePcm(pcm, modelPath, std::move(cancelled));
}

QString WhisperEngine::transcribeFile(const QString &path, std::function<bool()> cancelled) {
	auto promise = std::make_shared<std::promise<QString>>();
	auto future = promise->get_future();
	_impl->worker.post([this, promise, path, cancelled = std::move(cancelled)]() mutable {
		try {
			promise->set_value(runTranscribeFile(path, QString(), std::move(cancelled)));
		} catch (...) {
			promise->set_value(QString());
		}
	});
	return future.get();
}

QString WhisperEngine::transcribeBytes(
		const QByteArray &audioBytes,
		const QString &extensionHint,
		std::function<bool()> cancelled) {
	Q_UNUSED(extensionHint);
	if (audioBytes.isEmpty() || (cancelled && cancelled())) {
		return QString();
	}
	auto promise = std::make_shared<std::promise<QString>>();
	auto future = promise->get_future();
	_impl->worker.post([this, promise, audioBytes, cancelled = std::move(cancelled)]() mutable {
		try {
			if (cancelled && cancelled()) {
				promise->set_value(QString());
				return;
			}
#if SPARK_WHISPER_HAS_FFMPEG
			const auto pcm = DecodeBytesToPcm16kMono(audioBytes, cancelled);
			const QString text = runTranscribePcm(
				pcm, QString(), std::move(cancelled)).trimmed();
			promise->set_value(text);
#else
			promise->set_value(QString());
#endif
		} catch (...) {
			promise->set_value(QString());
		}
	});
	return future.get();
}

QString WhisperEngine::transcribePcm(const QVector<float> &pcm16kMono) {
	auto promise = std::make_shared<std::promise<QString>>();
	auto future = promise->get_future();
	_impl->worker.post([this, promise, pcm16kMono]() {
		promise->set_value(runTranscribePcm(pcm16kMono, QString()));
	});
	return future.get();
}

QVector<float> WhisperEngine::decodeToPcm16kMono(const QString &path,
		std::function<bool()> cancelled) {
	QVector<float> pcm;
	if ((cancelled && cancelled()) || !QFileInfo::exists(path)) {
		return pcm;
	}
#if !SPARK_WHISPER_HAS_FFMPEG
	[[maybe_unused]] const QString &requestedPath = path;
	return pcm;
#else
	const QByteArray utf8 = QDir::toNativeSeparators(path).toUtf8();
	AVFormatContext *format = nullptr;
	if (avformat_open_input(&format, utf8.constData(), nullptr, nullptr) < 0) {
		return pcm;
	}
	pcm = DecodeFormatToPcm16kMono(format, cancelled);
	avformat_close_input(&format);
	return pcm;
#endif
}

} // namespace Spark

#if defined(SPARK_AI_MODULE_TU)
// ---------------------------------------------------------------------------
// Hidden SHARED-module C ABI (only these symbols carry default visibility).
// Only the module TU compiles this block; the application TU declares
// (dllimport) and calls these functions instead of linking a second ggml tree.
// ---------------------------------------------------------------------------
extern "C" {

SPARK_AI_EXPORT int spark_ai_whisper_transcribe_file(
		const char *model,
		const char *path,
		void (*on_text)(const char *, void *),
		void *userdata) {
	if (!path) {
		return 1;
	}
	if (model) {
		g_moduleModelPath.assign(model);
	}
	auto &engine = Spark::WhisperEngine::instance();
	const QString text = engine.transcribeFile(QString::fromUtf8(path));
	const QByteArray utf8 = text.toUtf8();
	if (on_text) {
		on_text(utf8.constData(), userdata);
	}
	// A silent recording is a valid (empty) transcription, not an error.
	g_lastTranscribedBytes = text.size();
	return 0;
}

SPARK_AI_EXPORT int spark_ai_whisper_transcribe_pcm(
		const char *model,
		const float *pcm,
		int count,
		void (*on_text)(const char *, void *),
		void *userdata) {
	if (!pcm || count <= 0) {
		return 1;
	}
	if (model) {
		g_moduleModelPath.assign(model);
	}
	QVector<float> buffer;
	buffer.reserve(count);
	for (int i = 0; i < count; ++i) {
		buffer.push_back(pcm[i]);
	}
	auto &engine = Spark::WhisperEngine::instance();
	const QString text = engine.transcribePcm(buffer);
	const QByteArray utf8 = text.toUtf8();
	if (on_text) {
		on_text(utf8.constData(), userdata);
	}
	g_lastTranscribedBytes = text.size();
	return 0;
}

SPARK_AI_EXPORT int spark_ai_whisper_ready() {
	return Spark::WhisperEngine::instance().ready() ? 1 : 0;
}

SPARK_AI_EXPORT void spark_ai_whisper_unload() {
	Spark::WhisperEngine::instance().unload();
	g_moduleModelPath.clear();
}

} // extern "C"
#endif
