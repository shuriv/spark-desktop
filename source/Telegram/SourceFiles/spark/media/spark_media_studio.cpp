// Spark Desktop - Wave 2 Media Studio:
// #12 Real FFmpeg Voice & Round Video Circle Studio
// #13 Windows WASAPI Loopback PC Audio -> Voice Note
// #14 Voice Trim Silence & Pitch Shift
#include "spark/media/spark_media_studio.h"

#include "ffmpeg/ffmpeg_bytes_io_wrap.h"
#include "ffmpeg/ffmpeg_utility.h"
#include "spark/spark_i18n.h"

#include <QtCore/QByteArray>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QPointer>
#include <QtCore/QString>
#include <QtCore/QVector>
#include <QtGui/QCursor>
#include <QtGui/QImage>
#include <QtGui/QMouseEvent>
#include <QtGui/QPainter>
#include <QtGui/QPainterPath>
#include <QtGui/QTransform>
#include <QtGui/QWheelEvent>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <numeric>
#include <set>
#include <thread>
#include <utility>
#include <vector>

#if defined(SPARK_DESKTOP_BUILD)
#include "api/api_common.h"
#include "apiwrap.h"
#include "base/timer.h"
#include "base/weak_ptr.h"
#include "chat_helpers/compose/compose_show.h"
#include "core/application.h"
#include "spark/features/spark_nextgen.h"
#include "core/file_utilities.h"
#include "data/data_chat_participant_status.h"
#include "data/data_forum_topic.h"
#include "data/data_peer.h"
#include "data/data_session.h"
#include "data/data_types.h"
#include "data/data_user.h"
#include "dialogs/dialogs_indexed_list.h"
#include "dialogs/dialogs_main_list.h"
#include "dialogs/dialogs_row.h"
#include "history/history.h"
#include "main/main_session.h"
#include "settings/settings_common.h"
#include "ui/layers/generic_box.h"
#include "ui/painter.h"
#include "ui/rp_widget.h"
#include "ui/vertical_list.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/checkbox.h"
#include "ui/widgets/continuous_sliders.h"
#include "ui/widgets/discrete_sliders.h"
#include "ui/widgets/labels.h"
#include "ui/widgets/popup_menu.h"
#include "ui/wrap/slide_wrap.h"
#include "ui/wrap/vertical_layout.h"
#include "window/window_session_controller.h"
#include "styles/style_boxes.h"
#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "styles/style_settings.h"
#include "styles/style_widgets.h"

#include <crl/crl_async.h>
#include <crl/crl_on_main.h>
#include <rpl/rpl.h>
#endif // SPARK_DESKTOP_BUILD

#ifdef Q_OS_WIN
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <mmsystem.h>
#include <audioclient.h>
#include <ksmedia.h>
#include <mmdeviceapi.h>
#include <objbase.h>
#include <wrl/client.h>
#pragma comment(lib, "winmm.lib")
#ifdef small
#undef small
#endif
#ifdef min
#undef min
#endif
#ifdef max
#undef max
#endif
#ifdef hyper
#undef hyper
#endif
#ifdef interface
#undef interface
#endif
#endif // Q_OS_WIN

namespace Spark::MediaStudio {
namespace {

constexpr auto kVoiceSampleRate = 48'000;
constexpr auto kOpusBitRate = 32'000;
constexpr auto kRoundVideoFps = 30;
constexpr auto kRoundVideoBitRate = 1'500'000;
constexpr auto kRoundAudioBitRate = 64'000;
constexpr auto kWaveformSamplesCount = 100;
constexpr auto kSilenceWindowMs = 20;
constexpr auto kSilencePaddingMs = 80;
constexpr auto kSilenceMaxInternalMs = 350;
constexpr auto kDefaultSquareSize = 400;
constexpr auto kMaxLoopbackSeconds = 600; // 10 min safety cap

[[nodiscard]] QVector<uchar> ComputeWaveformFromFloatPcm(
		const std::vector<float> &pcm) {
	QVector<uchar> result(kWaveformSamplesCount, uchar(0));
	if (pcm.empty()) {
		return result;
	}
	std::vector<int32> peaks(kWaveformSamplesCount, 0);
	const auto total = pcm.size();
	for (auto i = 0; i < kWaveformSamplesCount; ++i) {
		const auto begin = (size_t(i) * total) / kWaveformSamplesCount;
		const auto end = std::min(
			total,
			std::max(
				begin + 1,
				(size_t(i + 1) * total) / kWaveformSamplesCount));
		float maxAbs = 0.0f;
		for (auto j = begin; j < end; ++j) {
			const float v = std::abs(pcm[j]);
			if (v > maxAbs) {
				maxAbs = v;
			}
		}
		peaks[i] = std::clamp(
			int32(std::llround(maxAbs * 32767.0f)),
			int32(0),
			int32(32767));
	}
	const auto sum = std::accumulate(peaks.begin(), peaks.end(), int64_t(0));
	const auto normPeak = std::max(
		int32(double(sum) * 1.8 / double(kWaveformSamplesCount)),
		int32(2500));
	for (auto i = 0; i < kWaveformSamplesCount; ++i) {
		const auto clamped = std::min(peaks[i], normPeak);
		result[i] = uchar(std::min<uint32>(
			31U,
			uint32(clamped) * 31U / uint32(normPeak)));
	}
	return result;
}

[[nodiscard]] std::vector<float> TrimAndCompressSilence(
		const std::vector<float> &pcm,
		int sampleRate) {
	if (pcm.empty() || sampleRate <= 0) {
		return pcm;
	}
	const auto winSamples = std::max(1, (sampleRate * kSilenceWindowMs) / 1000);
	const auto numWindows = int((pcm.size() + winSamples - 1) / winSamples);
	if (numWindows <= 0) {
		return pcm;
	}

	std::vector<float> rms(numWindows, 0.0f);
	float globalPeak = 0.0f;
	for (auto w = 0; w < numWindows; ++w) {
		const auto begin = size_t(w) * size_t(winSamples);
		const auto end = std::min(pcm.size(), begin + size_t(winSamples));
		double sqSum = 0.0;
		for (auto i = begin; i < end; ++i) {
			const float s = pcm[i];
			globalPeak = std::max(globalPeak, std::abs(s));
			sqSum += double(s) * double(s);
		}
		const auto count = std::max<size_t>(1, end - begin);
		rms[w] = float(std::sqrt(sqSum / double(count)));
	}

	if (globalPeak < 0.001f) {
		return pcm;
	}
	const float threshold = std::min(0.008f, std::max(0.0015f, globalPeak * 0.1f));

	std::vector<bool> active(numWindows, false);
	int firstActive = -1;
	int lastActive = -1;
	for (auto w = 0; w < numWindows; ++w) {
		if (rms[w] >= threshold) {
			active[w] = true;
			if (firstActive < 0) {
				firstActive = w;
			}
			lastActive = w;
		}
	}
	if (firstActive < 0) {
		return pcm;
	}

	const int padWindows = std::max(1, kSilencePaddingMs / kSilenceWindowMs); // 4
	const int maxInternalWindows = std::max(1, kSilenceMaxInternalMs / kSilenceWindowMs); // 17
	const int leadStart = std::max(0, firstActive - padWindows);
	const int trailEnd = std::min(numWindows, lastActive + 1 + padWindows);

	std::vector<bool> keep(numWindows, false);
	for (int w = leadStart; w < trailEnd; ++w) {
		keep[w] = true;
	}

	int w = firstActive;
	while (w <= lastActive) {
		if (active[w]) {
			++w;
			continue;
		}
		const int runStart = w;
		while (w <= lastActive && !active[w]) {
			++w;
		}
		const int runLen = w - runStart;
		if (runLen > maxInternalWindows) {
			const int keepHeadEnd = runStart + padWindows;
			const int keepTailStart = w - padWindows;
			for (int k = keepHeadEnd; k < keepTailStart; ++k) {
				keep[k] = false;
			}
		}
	}

	std::vector<float> out;
	out.reserve(pcm.size());
	for (int idx = 0; idx < numWindows; ++idx) {
		if (!keep[idx]) {
			continue;
		}
		const auto begin = size_t(idx) * size_t(winSamples);
		const auto end = std::min(pcm.size(), begin + size_t(winSamples));
		out.insert(out.end(), pcm.begin() + begin, pcm.begin() + end);
	}
	return out.empty() ? pcm : out;
}

[[nodiscard]] std::vector<float> ResampleMonoFloat(
		const std::vector<float> &in,
		int srcRate,
		int dstRate) {
	if (in.empty() || srcRate <= 0 || dstRate <= 0 || srcRate == dstRate) {
		return in;
	}
	AVChannelLayout layout = AV_CHANNEL_LAYOUT_MONO;
	auto swr = FFmpeg::MakeSwresamplePointer(
		&layout,
		AV_SAMPLE_FMT_FLT,
		srcRate,
		&layout,
		AV_SAMPLE_FMT_FLT,
		dstRate);
	if (!swr) {
		return in;
	}
	const int inSamples = int(in.size());
	const int cap = swr_get_out_samples(swr.get(), inSamples) + 64;
	std::vector<float> out(size_t(std::max(cap, 64)), 0.0f);
	const uint8_t *inPtr = reinterpret_cast<const uint8_t*>(in.data());
	uint8_t *outPtr = reinterpret_cast<uint8_t*>(out.data());
	const int produced = swr_convert(
		swr.get(),
		&outPtr,
		int(out.size()),
		&inPtr,
		inSamples);
	if (produced < 0) {
		return in;
	}
	int total = produced;
	const int flushCap = swr_get_out_samples(swr.get(), 0) + 64;
	if (total + flushCap > int(out.size())) {
		out.resize(size_t(total + flushCap), 0.0f);
	}
	uint8_t *flushPtr = reinterpret_cast<uint8_t*>(out.data() + total);
	const int flushed = swr_convert(
		swr.get(),
		&flushPtr,
		flushCap,
		nullptr,
		0);
	if (flushed > 0) {
		total += flushed;
	}
	out.resize(size_t(std::max(0, total)));
	return out;
}

// WSOLA time-scale modification followed by SwrContext pitch resampling
// preserves original duration while shifting pitch cleanly by 2^(semitones/12).
[[nodiscard]] std::vector<float> TimeStretchWsola(
		const std::vector<float> &in,
		double stretchFactor,
		int sampleRate) {
	if (in.empty() || stretchFactor <= 0.0 || std::abs(stretchFactor - 1.0) < 1e-4) {
		return in;
	}
	const int winSize = std::max(256, (sampleRate * 40) / 1000); // 40ms
	const int overlap = winSize / 2;                              // 20ms
	const int searchRadius = std::max(32, (sampleRate * 10) / 1000);
	if (int(in.size()) < winSize + searchRadius * 2) {
		return in;
	}

	const size_t targetLen = std::max<size_t>(
		size_t(winSize),
		size_t(std::llround(double(in.size()) * stretchFactor)));
	std::vector<float> out(targetLen + size_t(winSize), 0.0f);
	std::vector<float> norm(targetLen + size_t(winSize), 0.0f);

	std::vector<float> hann(winSize, 0.0f);
	constexpr double kPi = 3.14159265358979323846;
	for (int i = 0; i < winSize; ++i) {
		hann[i] = float(0.5 * (1.0 - std::cos((2.0 * kPi * i) / double(winSize - 1))));
	}

	const int synHop = winSize - overlap;
	const double anaHop = double(synHop) / stretchFactor;

	for (int i = 0; i < winSize; ++i) {
		out[i] = in[i] * hann[i];
		norm[i] = hann[i];
	}

	int prevAnaPos = 0;
	size_t synPos = size_t(synHop);
	double idealAna = anaHop;
	const int maxAnaStart = int(in.size()) - winSize;

	while (synPos < targetLen) {
		const int nominal = std::clamp(int(std::llround(idealAna)), 0, maxAnaStart);
		const int naturalPos = std::clamp(prevAnaPos + synHop, 0, maxAnaStart);

		int bestOffset = 0;
		double bestCorr = -1.0;
		const int minShift = std::max(-searchRadius, -nominal);
		const int maxShift = std::min(searchRadius, maxAnaStart - nominal);

		for (int delta = minShift; delta <= maxShift; delta += 2) {
			const int cand = nominal + delta;
			double num = 0.0;
			double denA = 1e-12;
			double denB = 1e-12;
			for (int i = 0; i < overlap; i += 2) {
				const double a = double(in[cand + i]);
				const double b = double(in[naturalPos + i]);
				num += a * b;
				denA += a * a;
				denB += b * b;
			}
			const double corr = num / std::sqrt(denA * denB);
			if (corr > bestCorr) {
				bestCorr = corr;
				bestOffset = delta;
			}
		}

		const int chosen = nominal + bestOffset;
		for (int i = 0; i < winSize; ++i) {
			const float w = hann[i];
			out[synPos + size_t(i)] += in[size_t(chosen + i)] * w;
			norm[synPos + size_t(i)] += w;
		}
		prevAnaPos = chosen;
		synPos += size_t(synHop);
		idealAna += anaHop;
	}

	out.resize(targetLen);
	for (size_t i = 0; i < targetLen; ++i) {
		if (norm[i] > 1e-4f) {
			out[i] /= norm[i];
		}
		out[i] = std::clamp(out[i], -1.0f, 1.0f);
	}
	return out;
}

[[nodiscard]] std::vector<float> ApplyPitchSemitones(
		const std::vector<float> &in,
		int pitchSemitones,
		int sampleRate) {
	const int clamped = std::clamp(pitchSemitones, -6, 6);
	if (clamped == 0 || in.empty()) {
		return in;
	}
	const double factor = std::pow(2.0, double(clamped) / 12.0);
	const int virtualSrcRate = std::max(8000, int(std::llround(double(sampleRate) * factor)));
	if (int(in.size()) >= sampleRate / 10) {
		const auto stretched = TimeStretchWsola(in, factor, sampleRate);
		return ResampleMonoFloat(stretched, virtualSrcRate, sampleRate);
	}
	return ResampleMonoFloat(in, virtualSrcRate, sampleRate);
}

[[nodiscard]] bool DecodeAudioStreamTo48kMonoFloat(
		AVFormatContext *fmtCtx,
		std::vector<float> &outPcm,
		QString *errorOut) {
	outPcm.clear();
	if (!fmtCtx) {
		if (errorOut) {
			*errorOut = Spark::Tr(
				"Invalid audio input context.",
				"Недопустимый контекст аудиовхода.",
				"Ungültiger Audio-Eingabekontext.");
		}
		return false;
	}
	const auto infoErr = FFmpeg::AvErrorWrap(avformat_find_stream_info(fmtCtx, nullptr));
	if (infoErr) {
		if (errorOut) {
			*errorOut = infoErr.text();
		}
		return false;
	}
	const int streamIdx = av_find_best_stream(
		fmtCtx,
		AVMEDIA_TYPE_AUDIO,
		-1,
		-1,
		nullptr,
		0);
	if (streamIdx < 0) {
		if (errorOut) {
			*errorOut = Spark::Tr(
				"No audio stream found in input.",
				"Аудиопоток во входном файле не найден.",
				"Kein Audiostream in der Eingabe gefunden.");
		}
		return false;
	}

	auto dec = FFmpeg::MakeCodecPointer({ .stream = fmtCtx->streams[streamIdx] });
	if (!dec) {
		if (errorOut) {
			*errorOut = Spark::Tr(
				"Failed to initialize audio decoder.",
				"Не удалось инициализировать аудиодекодер.",
				"Audiodecoder konnte nicht initialisiert werden.");
		}
		return false;
	}

	AVChannelLayout outLayout = AV_CHANNEL_LAYOUT_MONO;
	AVChannelLayout srcLayout = {};
	if (dec->ch_layout.nb_channels <= 0
		|| dec->ch_layout.order == AV_CHANNEL_ORDER_UNSPEC) {
		av_channel_layout_default(&srcLayout, std::max(1, dec->ch_layout.nb_channels));
	} else {
		av_channel_layout_copy(&srcLayout, &dec->ch_layout);
	}
	auto swr = FFmpeg::MakeSwresamplePointer(
		&srcLayout,
		dec->sample_fmt,
		dec->sample_rate,
		&outLayout,
		AV_SAMPLE_FMT_FLT,
		kVoiceSampleRate);
	av_channel_layout_uninit(&srcLayout);
	if (!swr) {
		if (errorOut) {
			*errorOut = Spark::Tr(
				"Failed to initialize audio resampler.",
				"Не удалось инициализировать ресемплер аудио.",
				"Audio-Resampler konnte nicht initialisiert werden.");
		}
		return false;
	}

	auto frame = FFmpeg::MakeFramePointer();
	FFmpeg::Packet pkt;
	if (!frame) {
		return false;
	}

	const auto drainDecoder = [&] {
		while (true) {
			const int rc = avcodec_receive_frame(dec.get(), frame.get());
			if (rc == AVERROR(EAGAIN) || rc == AVERROR_EOF) {
				break;
			}
			if (rc < 0) {
				break;
			}
			AVChannelLayout frameLayout = {};
			if (frame->ch_layout.nb_channels > 0
				&& frame->ch_layout.order != AV_CHANNEL_ORDER_UNSPEC) {
				av_channel_layout_copy(&frameLayout, &frame->ch_layout);
			} else {
				av_channel_layout_default(
					&frameLayout,
					std::max(1, frame->ch_layout.nb_channels));
			}
			const auto frameFmt = AVSampleFormat(frame->format);
			const int frameRate = (frame->sample_rate > 0)
				? frame->sample_rate
				: dec->sample_rate;
			swr = FFmpeg::MakeSwresamplePointer(
				&frameLayout,
				frameFmt,
				frameRate,
				&outLayout,
				AV_SAMPLE_FMT_FLT,
				kVoiceSampleRate,
				&swr);
			av_channel_layout_uninit(&frameLayout);
			if (!swr) {
				av_frame_unref(frame.get());
				return false;
			}
			const int cap = swr_get_out_samples(swr.get(), frame->nb_samples) + 32;
			std::vector<float> tmp(size_t(std::max(cap, 32)), 0.0f);
			uint8_t *outPtr = reinterpret_cast<uint8_t*>(tmp.data());
			const int produced = swr_convert(
				swr.get(),
				&outPtr,
				int(tmp.size()),
				const_cast<const uint8_t**>(frame->extended_data),
				frame->nb_samples);
			if (produced > 0) {
				outPcm.insert(outPcm.end(), tmp.begin(), tmp.begin() + produced);
			}
			av_frame_unref(frame.get());
		}
		return true;
	};

	while (av_read_frame(fmtCtx, &pkt.fields()) >= 0) {
		if (pkt.fields().stream_index == streamIdx) {
			if (avcodec_send_packet(dec.get(), &pkt.fields()) >= 0) {
				if (!drainDecoder()) {
					av_packet_unref(&pkt.fields());
					return false;
				}
			}
		}
		av_packet_unref(&pkt.fields());
	}

	avcodec_send_packet(dec.get(), nullptr);
	drainDecoder();

	while (true) {
		const int rem = swr_get_out_samples(swr.get(), 0);
		if (rem <= 0) {
			break;
		}
		std::vector<float> tmp(size_t(rem + 32), 0.0f);
		uint8_t *outPtr = reinterpret_cast<uint8_t*>(tmp.data());
		const int produced = swr_convert(swr.get(), &outPtr, int(tmp.size()), nullptr, 0);
		if (produced <= 0) {
			break;
		}
		outPcm.insert(outPcm.end(), tmp.begin(), tmp.begin() + produced);
	}

	if (outPcm.empty() && errorOut) {
		*errorOut = Spark::Tr(
			"Decoded audio stream is empty.",
			"Декодированный аудиопоток пуст.",
			"Dekodierter Audiostream ist leer.");
	}
	return !outPcm.empty();
}

[[nodiscard]] bool EncodeFloatPcmToOpusOgg(
		const std::vector<float> &pcm,
		QByteArray &outBytes,
		QString *errorOut) {
	outBytes.clear();
	if (pcm.empty()) {
		if (errorOut) {
			*errorOut = Spark::Tr(
				"Cannot encode empty audio.",
				"Невозможно закодировать пустое аудио.",
				"Leeres Audio kann nicht kodiert werden.");
		}
		return false;
	}

	FFmpeg::WriteBytesWrap writeWrap;
	auto fmt = FFmpeg::MakeWriteFormatPointer(
		static_cast<void*>(&writeWrap),
		nullptr,
		&FFmpeg::WriteBytesWrap::Write,
		&FFmpeg::WriteBytesWrap::Seek,
		"opus"_q);
	if (!fmt) {
		fmt = FFmpeg::MakeWriteFormatPointer(
			static_cast<void*>(&writeWrap),
			nullptr,
			&FFmpeg::WriteBytesWrap::Write,
			&FFmpeg::WriteBytesWrap::Seek,
			"ogg"_q);
	}
	if (!fmt) {
		if (errorOut) {
			*errorOut = Spark::Tr(
				"FFmpeg Opus/Ogg muxer is unavailable.",
				"Мультиплексор FFmpeg Opus/Ogg недоступен.",
				"FFmpeg Opus/Ogg-Muxer ist nicht verfügbar.");
		}
		return false;
	}

	const auto *codec = avcodec_find_encoder(AV_CODEC_ID_OPUS);
	if (!codec) {
		if (errorOut) {
			*errorOut = Spark::Tr(
				"FFmpeg Opus encoder is unavailable.",
				"Кодер FFmpeg Opus недоступен.",
				"FFmpeg Opus-Encoder ist nicht verfügbar.");
		}
		return false;
	}

	AVStream *stream = avformat_new_stream(fmt.get(), codec);
	if (!stream) {
		return false;
	}
	auto enc = FFmpeg::CodecPointer(avcodec_alloc_context3(codec));
	if (!enc) {
		return false;
	}
	enc->sample_fmt = AV_SAMPLE_FMT_FLTP;
	enc->bit_rate = kOpusBitRate;
	enc->ch_layout = AV_CHANNEL_LAYOUT_MONO;
	enc->sample_rate = kVoiceSampleRate;
	enc->time_base = AVRational{ 1, kVoiceSampleRate };
	if (fmt->oformat->flags & AVFMT_GLOBALHEADER) {
		enc->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
	}

	if (const auto err = FFmpeg::AvErrorWrap(avcodec_open2(enc.get(), codec, nullptr))) {
		if (errorOut) {
			*errorOut = err.text();
		}
		return false;
	}
	if (const auto err = FFmpeg::AvErrorWrap(
			avcodec_parameters_from_context(stream->codecpar, enc.get()))) {
		if (errorOut) {
			*errorOut = err.text();
		}
		return false;
	}
	stream->time_base = enc->time_base;

	if (const auto err = FFmpeg::AvErrorWrap(avformat_write_header(fmt.get(), nullptr))) {
		if (errorOut) {
			*errorOut = err.text();
		}
		return false;
	}

	const int frameSamples = (enc->frame_size > 0) ? enc->frame_size : 960;
	auto frame = FFmpeg::MakeFramePointer();
	if (!frame) {
		return false;
	}
	frame->format = enc->sample_fmt;
	av_channel_layout_copy(&frame->ch_layout, &enc->ch_layout);
	frame->sample_rate = enc->sample_rate;
	frame->nb_samples = frameSamples;
	if (const auto err = FFmpeg::AvErrorWrap(av_frame_get_buffer(frame.get(), 0))) {
		if (errorOut) {
			*errorOut = err.text();
		}
		return false;
	}

	FFmpeg::Packet pkt;
	const auto flushPackets = [&]() -> bool {
		while (true) {
			const int rc = avcodec_receive_packet(enc.get(), &pkt.fields());
			if (rc == AVERROR(EAGAIN) || rc == AVERROR_EOF) {
				return true;
			}
			if (rc < 0) {
				if (errorOut) {
					*errorOut = FFmpeg::AvErrorWrap(rc).text();
				}
				return false;
			}
			av_packet_rescale_ts(&pkt.fields(), enc->time_base, stream->time_base);
			pkt.fields().stream_index = stream->index;
			const int wrc = av_interleaved_write_frame(fmt.get(), &pkt.fields());
			av_packet_unref(&pkt.fields());
			if (wrc < 0) {
				if (errorOut) {
					*errorOut = FFmpeg::AvErrorWrap(wrc).text();
				}
				return false;
			}
		}
	};

	size_t offset = 0;
	int64_t pts = 0;
	while (offset < pcm.size()) {
		if (av_frame_make_writable(frame.get()) < 0) {
			return false;
		}
		const size_t chunk = std::min(size_t(frameSamples), pcm.size() - offset);
		auto *dst = reinterpret_cast<float*>(frame->data[0]);
		std::memcpy(dst, pcm.data() + offset, chunk * sizeof(float));
		if (chunk < size_t(frameSamples)) {
			std::fill(dst + chunk, dst + frameSamples, 0.0f);
		}
		frame->nb_samples = frameSamples;
		frame->pts = pts;
		pts += frameSamples;
		offset += chunk;

		if (const auto err = FFmpeg::AvErrorWrap(avcodec_send_frame(enc.get(), frame.get()))) {
			if (errorOut) {
				*errorOut = err.text();
			}
			return false;
		}
		if (!flushPackets()) {
			return false;
		}
	}

	if (const auto err = FFmpeg::AvErrorWrap(avcodec_send_frame(enc.get(), nullptr))) {
		if (errorOut) {
			*errorOut = err.text();
		}
		return false;
	}
	if (!flushPackets()) {
		return false;
	}
	if (const auto err = FFmpeg::AvErrorWrap(av_write_trailer(fmt.get()))) {
		if (errorOut) {
			*errorOut = err.text();
		}
		return false;
	}

	outBytes = std::move(writeWrap.content);
	return !outBytes.isEmpty();
}

[[nodiscard]] VoiceTranscodeResult ProcessPcmAndEncodeVoice(
		std::vector<float> pcm,
		const VoiceTranscodeOptions &options) {
	VoiceTranscodeResult res;
	if (pcm.empty()) {
		res.error = Spark::Tr(
			"Audio contains no samples.",
			"Аудио не содержит сэмплов.",
			"Audio enthält keine Samples.");
		return res;
	}

	const size_t startIdx = (options.trimStartSec > 0.0)
		? std::min<size_t>(
			pcm.size(),
			size_t(std::llround(options.trimStartSec * double(kVoiceSampleRate))))
		: 0;
	const size_t endIdx = (options.trimEndSec > 0.0)
		? std::min<size_t>(
			pcm.size(),
			size_t(std::llround(options.trimEndSec * double(kVoiceSampleRate))))
		: pcm.size();
	if (endIdx <= startIdx) {
		res.error = Spark::Tr(
			"Selected trim range is empty.",
			"Выбранный диапазон обрезки пуст.",
			"Der ausgewählte Schnittbereich ist leer.");
		return res;
	}
	if (startIdx > 0 || endIdx < pcm.size()) {
		pcm.assign(pcm.begin() + startIdx, pcm.begin() + endIdx);
	}

	if (options.trimSilence) {
		pcm = TrimAndCompressSilence(pcm, kVoiceSampleRate);
	}
	if (options.pitchSemitones != 0) {
		pcm = ApplyPitchSemitones(pcm, options.pitchSemitones, kVoiceSampleRate);
	}
	if (pcm.empty()) {
		res.error = Spark::Tr(
			"Processed audio is empty.",
			"Обработанное аудио пусто.",
			"Verarbeitetes Audio ist leer.");
		return res;
	}

	res.waveform = ComputeWaveformFromFloatPcm(pcm);
	res.durationMs = std::max(
		1,
		int((int64_t(pcm.size()) * 1000LL) / int64_t(kVoiceSampleRate)));
	res.ok = EncodeFloatPcmToOpusOgg(pcm, res.oggOpusBytes, &res.error);
	return res;
}

[[nodiscard]] bool DecodeAudioBytesTo48kMonoFloat(
		const QByteArray &bytes,
		std::vector<float> &outPcm,
		QString *errorOut) {
	outPcm.clear();
	if (bytes.isEmpty()) {
		if (errorOut) {
			*errorOut = Spark::Tr(
				"Input audio bytes are empty.",
				"Входные аудиоданные пусты.",
				"Eingabe-Audiodaten sind leer.");
		}
		return false;
	}
	FFmpeg::ReadBytesWrap wrap{
		.size = bytes.size(),
		.data = reinterpret_cast<const uchar*>(bytes.constData()),
	};
	auto fmt = FFmpeg::MakeFormatPointer(
		&wrap,
		&FFmpeg::ReadBytesWrap::Read,
		nullptr,
		&FFmpeg::ReadBytesWrap::Seek);
	if (!fmt) {
		if (errorOut) {
			*errorOut = Spark::Tr(
				"Failed to demux voice audio bytes.",
				"Не удалось разобрать байты голосового сообщения.",
				"Sprachnachricht-Bytes konnten nicht demultiplext werden.");
		}
		return false;
	}
	return DecodeAudioStreamTo48kMonoFloat(fmt.get(), outPcm, errorOut);
}

[[nodiscard]] QRect ComputeSquareCropRect(
		int w,
		int h,
		double cropZoom,
		double cropOffsetX,
		double cropOffsetY) {
	if (w <= 0 || h <= 0) {
		return {};
	}
	const int baseSide = std::min(w, h);
	const double zoom = std::clamp(cropZoom, 1.0, 3.0);
	const int cropSide = std::clamp(
		int(std::llround(double(baseSide) / zoom)),
		1,
		baseSide);
	const int maxX = std::max(0, w - cropSide);
	const int maxY = std::max(0, h - cropSide);
	const double ox = std::clamp(cropOffsetX, -1.0, 1.0);
	const double oy = std::clamp(cropOffsetY, -1.0, 1.0);
	const int fx = std::clamp(
		int(std::llround(((ox + 1.0) * 0.5) * double(maxX))),
		0,
		maxX);
	const int fy = std::clamp(
		int(std::llround(((oy + 1.0) * 0.5) * double(maxY))),
		0,
		maxY);
	return QRect(fx, fy, cropSide, cropSide);
}

[[nodiscard]] QImage FrameToOrientedBgra(
		not_null<AVFrame*> srcFrame,
		int rotation,
		FFmpeg::SwscalePointer &toBgraSws,
		QImage &bgraStorage) {
	if (srcFrame->width <= 0 || srcFrame->height <= 0) {
		return {};
	}
	const QSize srcSize(srcFrame->width, srcFrame->height);
	if (!FFmpeg::GoodStorageForFrame(bgraStorage, srcSize)) {
		bgraStorage = FFmpeg::CreateFrameStorage(srcSize);
		if (bgraStorage.isNull()) {
			return {};
		}
	}
	toBgraSws = FFmpeg::MakeSwscalePointer(
		srcSize,
		srcFrame->format,
		srcSize,
		AV_PIX_FMT_BGRA,
		&toBgraSws);
	if (!toBgraSws) {
		return {};
	}
	uint8_t *dstSlice[1] = { bgraStorage.bits() };
	int dstStride[1] = { int(bgraStorage.bytesPerLine()) };
	sws_scale(
		toBgraSws.get(),
		srcFrame->data,
		srcFrame->linesize,
		0,
		srcFrame->height,
		dstSlice,
		dstStride);

	QImage oriented = bgraStorage;
	if (rotation == 90 || rotation == 180 || rotation == 270) {
		QTransform xform;
		xform.rotate(rotation);
		oriented = bgraStorage.transformed(xform);
		if (oriented.format() != QImage::Format_ARGB32_Premultiplied) {
			oriented = oriented.convertToFormat(QImage::Format_ARGB32_Premultiplied);
		}
	}
	return oriented;
}

[[nodiscard]] QImage FrameToCenteredSquareBgra(
		not_null<AVFrame*> srcFrame,
		int rotation,
		int targetSize,
		FFmpeg::SwscalePointer &toBgraSws,
		QImage &bgraStorage,
		double cropZoom = 1.0,
		double cropOffsetX = 0.0,
		double cropOffsetY = 0.0) {
	QImage oriented = FrameToOrientedBgra(srcFrame, rotation, toBgraSws, bgraStorage);
	if (oriented.isNull()) {
		return {};
	}
	const QRect cropRect = ComputeSquareCropRect(
		oriented.width(),
		oriented.height(),
		cropZoom,
		cropOffsetX,
		cropOffsetY);
	if (!cropRect.isValid() || cropRect.isEmpty()) {
		return {};
	}
	return oriented.copy(cropRect)
		.scaled(targetSize, targetSize, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
		.convertToFormat(QImage::Format_ARGB32_Premultiplied);
}

[[nodiscard]] QImage ExtractOrientedVideoFrame(
		const QString &filePath,
		double atSeconds = 0.0,
		int maxPreviewDim = 960) {
	if (filePath.trimmed().isEmpty()) {
		return {};
	}
	FFmpeg::ReadFileWrap wrap;
	wrap.file.setFileName(filePath);
	if (!wrap.file.open(QIODevice::ReadOnly)) {
		return {};
	}
	auto fmt = FFmpeg::MakeFormatPointer(
		&wrap,
		&FFmpeg::ReadFileWrap::Read,
		nullptr,
		&FFmpeg::ReadFileWrap::Seek);
	if (!fmt || avformat_find_stream_info(fmt.get(), nullptr) < 0) {
		return {};
	}

	const int vIdx = av_find_best_stream(
		fmt.get(),
		AVMEDIA_TYPE_VIDEO,
		-1,
		-1,
		nullptr,
		0);
	if (vIdx < 0) {
		return {};
	}
	AVStream *vStream = fmt->streams[vIdx];
	auto dec = FFmpeg::MakeCodecPointer({ .stream = vStream });
	if (!dec) {
		return {};
	}
	const int rotation = FFmpeg::ReadRotationFromMetadata(vStream);
	const int64_t baseUsec = (fmt->start_time != AV_NOPTS_VALUE)
		? fmt->start_time
		: 0;
	const int64_t targetUsec = baseUsec
		+ std::llround(std::max(0.0, atSeconds) * 1'000'000.0);

	if (atSeconds > 0.0) {
		av_seek_frame(fmt.get(), -1, targetUsec, AVSEEK_FLAG_BACKWARD);
		avcodec_flush_buffers(dec.get());
	}

	auto frame = FFmpeg::MakeFramePointer();
	if (!frame) {
		return {};
	}
	FFmpeg::Packet pkt;
	FFmpeg::SwscalePointer toBgraSws;
	QImage bgraStorage;
	QImage fallbackImage;

	const auto finalizeOriented = [&](QImage img) -> QImage {
		if (img.isNull()) {
			return {};
		}
		if (maxPreviewDim > 0
			&& (img.width() > maxPreviewDim || img.height() > maxPreviewDim)) {
			img = img.scaled(
				maxPreviewDim,
				maxPreviewDim,
				Qt::KeepAspectRatio,
				Qt::SmoothTransformation);
		} else {
			img = img.copy();
		}
		return img.convertToFormat(QImage::Format_ARGB32_Premultiplied);
	};

	const auto inspectDecoded = [&]() -> QImage {
		while (avcodec_receive_frame(dec.get(), frame.get()) == 0) {
			const int64_t ts = (frame->best_effort_timestamp != AV_NOPTS_VALUE)
				? frame->best_effort_timestamp
				: frame->pts;
			const int64_t ptsUsec = (ts != AV_NOPTS_VALUE)
				? av_rescale_q(ts, vStream->time_base, AVRational{ 1, 1'000'000 })
				: targetUsec;
			QImage oriented = FrameToOrientedBgra(
				frame.get(),
				rotation,
				toBgraSws,
				bgraStorage);
			av_frame_unref(frame.get());
			if (!oriented.isNull()) {
				fallbackImage = finalizeOriented(oriented);
				if (atSeconds <= 0.0 || ptsUsec >= targetUsec) {
					return fallbackImage;
				}
			}
		}
		return {};
	};

	while (av_read_frame(fmt.get(), &pkt.fields()) >= 0) {
		if (pkt.fields().stream_index == vIdx) {
			if (avcodec_send_packet(dec.get(), &pkt.fields()) >= 0) {
				if (QImage img = inspectDecoded(); !img.isNull()) {
					av_packet_unref(&pkt.fields());
					return img;
				}
			}
		}
		av_packet_unref(&pkt.fields());
	}
	avcodec_send_packet(dec.get(), nullptr);
	if (QImage img = inspectDecoded(); !img.isNull()) {
		return img;
	}
	return fallbackImage;
}

[[nodiscard]] double ProbeMediaDurationSec(const QString &filePath) {
	FFmpeg::ReadFileWrap wrap;
	wrap.file.setFileName(filePath);
	if (!wrap.file.open(QIODevice::ReadOnly)) {
		return 0.0;
	}
	auto fmt = FFmpeg::MakeFormatPointer(
		&wrap,
		&FFmpeg::ReadFileWrap::Read,
		nullptr,
		&FFmpeg::ReadFileWrap::Seek);
	if (!fmt) {
		return 0.0;
	}
	if (avformat_find_stream_info(fmt.get(), nullptr) < 0) {
		return 0.0;
	}
	if (fmt->duration != AV_NOPTS_VALUE && fmt->duration > 0) {
		return double(fmt->duration) / double(AV_TIME_BASE);
	}
	return 0.0;
}

#if defined(SPARK_DESKTOP_BUILD)

[[nodiscard]] QString FormatMmSs(int totalSeconds) {
	const int clamped = std::max(0, totalSeconds);
	const int mins = clamped / 60;
	const int secs = clamped % 60;
	return QStringLiteral("%1:%2")
		.arg(mins, 2, 10, QChar('0'))
		.arg(secs, 2, 10, QChar('0'));
}

[[nodiscard]] QString FormatSecLabel(double seconds) {
	return QString::number(std::max(0.0, seconds), 'f', 1) + u"s"_q;
}

[[nodiscard]] ::VoiceWaveform ToTdWaveform(const QVector<uchar> &wf) {
	::VoiceWaveform out;
	out.reserve(wf.size());
	for (const uchar v : wf) {
		out.push_back(static_cast<signed char>(std::min<uchar>(v, 31)));
	}
	return out;
}

[[nodiscard]] PeerData *ResolveTargetPeer(
		not_null<Main::Session*> session,
		::PeerId targetPeerId) {
	if (targetPeerId) {
		if (const auto loaded = session->data().peerLoaded(targetPeerId)) {
			return loaded;
		}
		return session->data().peer(targetPeerId);
	}
	return session->user();
}

[[nodiscard]] PeerData *ResolveInitialTargetPeer(
		not_null<Window::SessionController*> controller,
		PeerData *explicitPeer,
		qint64 &topicRootMsgId) {
	if (explicitPeer) {
		return explicitPeer;
	}
	const auto activeKey = controller->activeChatCurrent();
	if (PeerData *activePeer = activeKey.peer();
			activePeer && ::Data::CanSendAnything(activePeer)) {
		if (topicRootMsgId == 0) {
			if (const auto topic = activeKey.topic()) {
				topicRootMsgId = qint64(topic->rootId().bare);
			}
		}
		return activePeer;
	}
	return controller->session().user();
}

[[nodiscard]] QString FormatTargetPeerLabel(
		not_null<Main::Session*> session,
		::PeerId peerId) {
	PeerData *peer = ResolveTargetPeer(session, peerId);
	if (!peer || peer->isSelf()) {
		return Spark::Tr("Saved Messages", "Избранное", "Gespeichertes");
	}
	return peer->name();
}

struct TargetChatSelection {
	::PeerId peerId;
	qint64 topicRootMsgId = 0;
	rpl::variable<QString> label;
};

::Settings::Button *AddTargetChatPickerRow(
		not_null<::Ui::VerticalLayout*> container,
		base::weak_ptr<Window::SessionController> weakCtrl,
		base::weak_ptr<Main::Session> weakSession,
		std::shared_ptr<TargetChatSelection> targetSel) {
	const auto button = ::Settings::AddButtonWithLabel(
		container,
		Spark::TrValue("Target Chat", "Целевой чат", "Zielchat"),
		targetSel->label.value(),
		st::settingsButton,
		{ &st::menuIconChats });

	Spark::UiLangChanged() | rpl::on_next([weakSession, targetSel] {
		if (const auto session = weakSession.get()) {
			targetSel->label = FormatTargetPeerLabel(session, targetSel->peerId);
		}
	}, button->lifetime());

	const auto menuHolder = button->lifetime().make_state<
		base::unique_qptr<::Ui::PopupMenu>
	>();

	button->setClickedCallback([=] {
		const auto ctrl = weakCtrl.get();
		const auto session = weakSession.get();
		if (!ctrl || !session) {
			return;
		}
		*menuHolder = base::make_unique_q<::Ui::PopupMenu>(
			button,
			st::popupMenuWithIcons);
		const auto menu = menuHolder->get();

		const auto selectPeer = [weakSession, targetSel](::PeerId newPeerId) {
			const auto strongSession = weakSession.get();
			if (!strongSession) {
				return;
			}
			if (newPeerId != targetSel->peerId) {
				targetSel->peerId = newPeerId;
				targetSel->topicRootMsgId = 0;
			}
			targetSel->label = FormatTargetPeerLabel(strongSession, newPeerId);
		};

		std::set<uint64> seenPeers;
		if (PeerData *activePeer = ctrl->activeChatCurrent().peer();
				activePeer && ::Data::CanSendAnything(activePeer)) {
			const ::PeerId activeId = activePeer->id;
			seenPeers.insert(activeId.value);
			const QString activeLabel = activePeer->isSelf()
				? Spark::Tr(
					"Saved Messages (Active)",
					"Избранное (текущий)",
					"Gespeichertes (Aktiv)")
				: Spark::Tr(
					"%1 (Active)",
					"%1 (текущий)",
					"%1 (Aktiv)").arg(activePeer->name());
			menu->addAction(
				activeLabel,
				[=] { selectPeer(activeId); },
				(activeId == targetSel->peerId)
					? &st::menuIconMarkRead
					: (activePeer->isSelf()
						? &st::menuIconSavedMessages
						: &st::menuIconShowInChat));
		}

		if (PeerData *selfPeer = session->user();
				selfPeer && seenPeers.insert(selfPeer->id.value).second) {
			const ::PeerId selfId = selfPeer->id;
			menu->addAction(
				Spark::Tr("Saved Messages", "Избранное", "Gespeichertes"),
				[=] { selectPeer(selfId); },
				(selfId == targetSel->peerId)
					? &st::menuIconMarkRead
					: &st::menuIconSavedMessages);
		}

		constexpr int kMaxRecentChats = 10;
		std::vector<PeerData*> recentPeers;
		recentPeers.reserve(kMaxRecentChats);
		for (const auto &row : session->data().chatsList(nullptr)->indexed()->all()) {
			if (int(recentPeers.size()) >= kMaxRecentChats) {
				break;
			}
			const auto history = row->history();
			if (!history || !history->peer) {
				continue;
			}
			PeerData *peer = history->peer;
			if (!::Data::CanSendAnything(peer)) {
				continue;
			}
			if (!seenPeers.insert(peer->id.value).second) {
				continue;
			}
			recentPeers.push_back(peer);
		}

		if (!recentPeers.empty()) {
			menu->addSeparator();
			for (PeerData *peer : recentPeers) {
				const ::PeerId pid = peer->id;
				const QString name = peer->isSelf()
					? Spark::Tr("Saved Messages", "Избранное", "Gespeichertes")
					: peer->name();
				menu->addAction(
					name,
					[=] { selectPeer(pid); },
					(pid == targetSel->peerId)
						? &st::menuIconMarkRead
						: &st::menuIconChats);
			}
		}

		menu->popup(::Ui::PopupMenu::ConstrainToParentScreen(menu, QCursor::pos()));
	});

	return button;
}

void SendVoiceOrCircleMessage(
		not_null<Window::SessionController*> controller,
		::PeerId targetPeerId,
		qint64 topicRootMsgId,
		const QByteArray &bytes,
		const QVector<uchar> &waveform,
		int durationMs,
		bool isRoundVideo) {
	auto &session = controller->session();
	auto *peer = ResolveTargetPeer(&session, targetPeerId);
	if (!peer) {
		controller->showToast(Spark::Tr(
			"Target chat is unavailable.",
			"Целевой чат недоступен.",
			"Zielchat ist nicht verfügbar."));
		return;
	}
	if (!::Data::CanSendAnything(peer)) {
		controller->showToast(Spark::Tr(
			"You cannot send messages to this chat.",
			"Вы не можете отправлять сообщения в этот чат.",
			"Du kannst keine Nachrichten an diesen Chat senden."));
		return;
	}
	auto action = Api::SendAction(session.data().history(peer));
	action.clearDraft = false;
	if (topicRootMsgId != 0) {
		action.replyTo.messageId = ::FullMsgId(
			peer->id,
			::MsgId(int64(topicRootMsgId)));
		action.replyTo.topicRootId = ::MsgId(int64(topicRootMsgId));
	}
	session.api().sendVoiceMessage(
		bytes,
		ToTdWaveform(waveform),
		crl::time(std::max(1, durationMs)),
		isRoundVideo,
		action);
}

class CirclePreviewWidget final : public ::Ui::RpWidget {
public:
	explicit CirclePreviewWidget(QWidget *parent) : ::Ui::RpWidget(parent) {
		setMinimumHeight(196);
		setMouseTracking(true);
		setToolTip(Spark::Tr(
			"Drag inside the circle to pan, scroll wheel to zoom.",
			"Перетаскивайте внутри кружка для смещения, колёсико — для масштаба.",
			"Im Kreis ziehen zum Verschieben, Mausrad zum Zoomen."));
	}

	void setFullImage(QImage image) {
		_fullImage = std::move(image);
		updateHoverCursor(mapFromGlobal(QCursor::pos()));
		update();
	}

	void setImage(QImage image) {
		setFullImage(std::move(image));
	}

	void setFraming(double zoom, double offsetX, double offsetY) {
		_cropZoom = std::clamp(zoom, 1.0, 3.0);
		_cropOffsetX = std::clamp(offsetX, -1.0, 1.0);
		_cropOffsetY = std::clamp(offsetY, -1.0, 1.0);
		update();
	}

	void setFramingChangedCallback(Fn<void(double, double, double)> callback) {
		_onFramingChanged = std::move(callback);
	}

protected:
	void paintEvent(QPaintEvent *) override {
		Painter p(this);
		p.setRenderHint(QPainter::Antialiasing, true);
		p.setRenderHint(QPainter::SmoothPixmapTransform, true);

		const QRect rect = circleRect();
		if (rect.width() <= 16) {
			return;
		}
		QPainterPath path;
		path.addEllipse(rect);

		p.save();
		p.setClipPath(path);
		if (!_fullImage.isNull()) {
			const QRect srcCrop = ComputeSquareCropRect(
				_fullImage.width(),
				_fullImage.height(),
				_cropZoom,
				_cropOffsetX,
				_cropOffsetY);
			p.drawImage(rect, _fullImage, srcCrop);
			if (_dragging) {
				QPen guidePen(QColor(255, 255, 255, 110), 1, Qt::DashLine);
				p.setPen(guidePen);
				p.drawLine(rect.center().x(), rect.top(), rect.center().x(), rect.bottom());
				p.drawLine(rect.left(), rect.center().y(), rect.right(), rect.center().y());
			}
		} else {
			p.fillRect(rect, st::windowBgOver);
			p.setPen(st::windowSubTextFg);
			p.drawText(
				rect,
				Qt::AlignCenter,
				Spark::Tr("No Preview", "Нет превью", "Keine Vorschau"));
		}
		p.restore();

		p.setPen(QPen(st::activeButtonBg->c, 2));
		p.setBrush(Qt::NoBrush);
		p.drawEllipse(rect);
	}

	void mousePressEvent(QMouseEvent *e) override {
		if (e->button() == Qt::LeftButton
			&& !_fullImage.isNull()
			&& circleRect().contains(e->pos())) {
			_dragging = true;
			_lastDragPos = e->pos();
			setCursor(Qt::ClosedHandCursor);
			update();
			e->accept();
			return;
		}
		::Ui::RpWidget::mousePressEvent(e);
	}

	void mouseMoveEvent(QMouseEvent *e) override {
		if (_dragging && !_fullImage.isNull()) {
			const QPoint delta = e->pos() - _lastDragPos;
			_lastDragPos = e->pos();
			const QRect rect = circleRect();
			if (rect.width() > 0) {
				const int w = _fullImage.width();
				const int h = _fullImage.height();
				const QRect srcCrop = ComputeSquareCropRect(
					w,
					h,
					_cropZoom,
					_cropOffsetX,
					_cropOffsetY);
				const double scale = double(srcCrop.width()) / double(rect.width());
				const int maxX = std::max(0, w - srcCrop.width());
				const int maxY = std::max(0, h - srcCrop.height());
				if (maxX > 0) {
					const double dOx = (-double(delta.x()) * scale) * (2.0 / double(maxX));
					_cropOffsetX = std::clamp(_cropOffsetX + dOx, -1.0, 1.0);
				}
				if (maxY > 0) {
					const double dOy = (-double(delta.y()) * scale) * (2.0 / double(maxY));
					_cropOffsetY = std::clamp(_cropOffsetY + dOy, -1.0, 1.0);
				}
				if (_onFramingChanged) {
					_onFramingChanged(_cropZoom, _cropOffsetX, _cropOffsetY);
				}
				update();
			}
			e->accept();
			return;
		}
		updateHoverCursor(e->pos());
		::Ui::RpWidget::mouseMoveEvent(e);
	}

	void mouseReleaseEvent(QMouseEvent *e) override {
		if (e->button() == Qt::LeftButton && _dragging) {
			_dragging = false;
			updateHoverCursor(e->pos());
			update();
			e->accept();
			return;
		}
		::Ui::RpWidget::mouseReleaseEvent(e);
	}

	void wheelEvent(QWheelEvent *e) override {
		if (!_fullImage.isNull() && circleRect().contains(e->position().toPoint())) {
			const int dy = e->angleDelta().y();
			if (dy != 0) {
				const double step = (dy > 0) ? 0.1 : -0.1;
				const double nextZoom = std::clamp(_cropZoom + step, 1.0, 3.0);
				if (std::abs(nextZoom - _cropZoom) > 1e-4) {
					_cropZoom = nextZoom;
					if (_onFramingChanged) {
						_onFramingChanged(_cropZoom, _cropOffsetX, _cropOffsetY);
					}
					update();
				}
				e->accept();
				return;
			}
		}
		::Ui::RpWidget::wheelEvent(e);
	}

private:
	[[nodiscard]] QRect circleRect() const {
		const int side = std::min(width(), height()) - 12;
		if (side <= 0) {
			return {};
		}
		return QRect((width() - side) / 2, (height() - side) / 2, side, side);
	}

	void updateHoverCursor(const QPoint &pos) {
		if (_dragging) {
			setCursor(Qt::ClosedHandCursor);
		} else if (!_fullImage.isNull() && circleRect().contains(pos)) {
			setCursor(Qt::OpenHandCursor);
		} else {
			unsetCursor();
		}
	}

	QImage _fullImage;
	double _cropZoom = 1.0;
	double _cropOffsetX = 0.0;
	double _cropOffsetY = 0.0;
	bool _dragging = false;
	QPoint _lastDragPos;
	Fn<void(double, double, double)> _onFramingChanged;
};

class PeakVuBarWidget final : public ::Ui::RpWidget {
public:
	explicit PeakVuBarWidget(QWidget *parent) : ::Ui::RpWidget(parent) {
		setMinimumHeight(20);
	}

	void setLevel(float level) {
		_level = std::clamp(level, 0.0f, 1.0f);
		update();
	}

protected:
	void paintEvent(QPaintEvent *) override {
		Painter p(this);
		p.setRenderHint(QPainter::Antialiasing, true);
		const QRectF bgRect(0, 4, width(), std::max(8, height() - 8));
		p.setPen(Qt::NoPen);
		p.setBrush(st::windowBgOver);
		p.drawRoundedRect(bgRect, 5, 5);

		if (_level > 0.005f) {
			const qreal fillW = std::max<qreal>(8.0, bgRect.width() * qreal(_level));
			const QRectF fillRect(bgRect.left(), bgRect.top(), fillW, bgRect.height());
			p.setBrush(st::activeButtonBg);
			p.drawRoundedRect(fillRect, 5, 5);
		}
	}

private:
	float _level = 0.0f;
};

#ifdef Q_OS_WIN
class WinWaveOutPreviewPlayer final {
public:
	WinWaveOutPreviewPlayer() = default;
	~WinWaveOutPreviewPlayer() {
		stop();
	}

	WinWaveOutPreviewPlayer(const WinWaveOutPreviewPlayer&) = delete;
	WinWaveOutPreviewPlayer &operator=(const WinWaveOutPreviewPlayer&) = delete;

	[[nodiscard]] bool isPlaying() const {
		return _playing.load(std::memory_order_acquire);
	}

	bool startFloatPcm(
			const std::vector<float> &pcm,
			int sampleRate,
			std::function<void()> onFinished = {}) {
		stop();
		if (pcm.empty() || sampleRate <= 0) {
			return false;
		}
		std::vector<int16_t> pcm16(pcm.size());
		for (size_t i = 0; i < pcm.size(); ++i) {
			const float clamped = std::clamp(pcm[i], -1.0f, 1.0f);
			pcm16[i] = static_cast<int16_t>(std::lrintf(clamped * 32767.0f));
		}
		return startInt16Pcm(std::move(pcm16), sampleRate, std::move(onFinished));
	}

	void stop() {
		_stopRequested.store(true, std::memory_order_release);
		{
			std::lock_guard<std::mutex> lock(_handleMutex);
			if (_doneEvent) {
				SetEvent(_doneEvent);
			}
			if (_hWaveOut) {
				waveOutReset(_hWaveOut);
			}
		}
		if (_thread.joinable()) {
			_thread.join();
		}
		_playing.store(false, std::memory_order_release);
	}

private:
	bool startInt16Pcm(
			std::vector<int16_t> pcm16,
			int sampleRate,
			std::function<void()> onFinished) {
		if (pcm16.empty() || sampleRate <= 0) {
			return false;
		}
		HANDLE ev = CreateEventW(nullptr, FALSE, FALSE, nullptr);
		if (!ev) {
			return false;
		}

		WAVEFORMATEX wfx = {};
		wfx.wFormatTag = WAVE_FORMAT_PCM;
		wfx.nChannels = 1;
		wfx.nSamplesPerSec = DWORD(sampleRate);
		wfx.wBitsPerSample = 16;
		wfx.nBlockAlign = 2;
		wfx.nAvgBytesPerSec = DWORD(sampleRate) * 2;
		wfx.cbSize = 0;

		HWAVEOUT hOut = nullptr;
		const MMRESULT openRes = waveOutOpen(
			&hOut,
			WAVE_MAPPER,
			&wfx,
			reinterpret_cast<DWORD_PTR>(ev),
			0,
			CALLBACK_EVENT);
		if (openRes != MMSYSERR_NOERROR || !hOut) {
			CloseHandle(ev);
			return false;
		}

		_stopRequested.store(false, std::memory_order_release);
		_playing.store(true, std::memory_order_release);
		{
			std::lock_guard<std::mutex> lock(_handleMutex);
			_hWaveOut = hOut;
			_doneEvent = ev;
		}

		_thread = std::thread([this, hOut, ev, sampleRate, pcm16 = std::move(pcm16), onFinished = std::move(onFinished)]() mutable {
			constexpr size_t kNumBufs = 2;
			const size_t chunkSamples = size_t(std::max(1024, sampleRate / 4)); // ~250ms chunks
			std::array<WAVEHDR, kNumBufs> hdrs = {};
			std::array<bool, kNumBufs> inFlight = { false, false };
			size_t offset = 0;
			bool failed = false;

			while (!_stopRequested.load(std::memory_order_acquire) && !failed) {
				for (size_t i = 0; i < kNumBufs; ++i) {
					if (inFlight[i] && (hdrs[i].dwFlags & WHDR_DONE)) {
						std::lock_guard<std::mutex> lock(_handleMutex);
						if (_hWaveOut) {
							waveOutUnprepareHeader(_hWaveOut, &hdrs[i], sizeof(WAVEHDR));
						}
						inFlight[i] = false;
					}
				}
				for (size_t i = 0; i < kNumBufs; ++i) {
					if (!inFlight[i]
						&& offset < pcm16.size()
						&& !_stopRequested.load(std::memory_order_acquire)) {
						const size_t count = std::min(chunkSamples, pcm16.size() - offset);
						hdrs[i] = {};
						hdrs[i].lpData = reinterpret_cast<LPSTR>(pcm16.data() + offset);
						hdrs[i].dwBufferLength = DWORD(count * sizeof(int16_t));
						std::lock_guard<std::mutex> lock(_handleMutex);
						if (_stopRequested.load(std::memory_order_acquire) || !_hWaveOut) {
							break;
						}
						if (waveOutPrepareHeader(_hWaveOut, &hdrs[i], sizeof(WAVEHDR)) != MMSYSERR_NOERROR) {
							failed = true;
							break;
						}
						if (waveOutWrite(_hWaveOut, &hdrs[i], sizeof(WAVEHDR)) != MMSYSERR_NOERROR) {
							waveOutUnprepareHeader(_hWaveOut, &hdrs[i], sizeof(WAVEHDR));
							failed = true;
							break;
						}
						inFlight[i] = true;
						offset += count;
					}
				}
				if (!inFlight[0] && !inFlight[1]) {
					break;
				}
				WaitForSingleObject(ev, 50);
			}

			{
				std::lock_guard<std::mutex> lock(_handleMutex);
				_hWaveOut = nullptr;
				_doneEvent = nullptr;
			}

			waveOutReset(hOut);
			for (int retry = 0; retry < 20; ++retry) {
				bool anyPending = false;
				for (size_t i = 0; i < kNumBufs; ++i) {
					if (inFlight[i] && !(hdrs[i].dwFlags & WHDR_DONE)) {
						anyPending = true;
					}
				}
				if (!anyPending) {
					break;
				}
				WaitForSingleObject(ev, 10);
			}
			for (size_t i = 0; i < kNumBufs; ++i) {
				if (inFlight[i]) {
					waveOutUnprepareHeader(hOut, &hdrs[i], sizeof(WAVEHDR));
					inFlight[i] = false;
				}
			}
			waveOutClose(hOut);
			CloseHandle(ev);

			const bool completedNormally = !_stopRequested.load(std::memory_order_acquire);
			_playing.store(false, std::memory_order_release);
			if (completedNormally && onFinished) {
				onFinished();
			}
		});
		return true;
	}

	std::atomic<bool> _playing{ false };
	std::atomic<bool> _stopRequested{ false };
	std::mutex _handleMutex;
	HWAVEOUT _hWaveOut = nullptr;
	HANDLE _doneEvent = nullptr;
	std::thread _thread;
};

struct AudioSourceProcess {
	DWORD pid = 0;
	QString exeName;
	QString windowTitle;
};

struct EnumAudioWindowsContext {
	DWORD selfPid = 0;
	std::set<DWORD> seenPids;
	std::vector<AudioSourceProcess> processes;
};

BOOL CALLBACK EnumAudioWindowProc(HWND hwnd, LPARAM lParam) {
	auto *ctx = reinterpret_cast<EnumAudioWindowsContext*>(lParam);
	if (!ctx || !IsWindowVisible(hwnd)) {
		return TRUE;
	}
	const LONG_PTR exStyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
	if (exStyle & WS_EX_TOOLWINDOW) {
		return TRUE;
	}
	const int titleLen = GetWindowTextLengthW(hwnd);
	if (titleLen <= 0) {
		return TRUE;
	}
	DWORD pid = 0;
	GetWindowThreadProcessId(hwnd, &pid);
	if (pid == 0 || pid == ctx->selfPid) {
		return TRUE;
	}
	if (ctx->seenPids.count(pid) != 0) {
		return TRUE;
	}

	std::wstring titleBuf(size_t(titleLen) + 1, L'\0');
	const int copied = GetWindowTextW(hwnd, titleBuf.data(), titleLen + 1);
	if (copied <= 0) {
		return TRUE;
	}
	const QString title = QString::fromWCharArray(titleBuf.data(), copied).trimmed();
	if (title.isEmpty()) {
		return TRUE;
	}

	QString exeName;
	HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
	if (hProc) {
		wchar_t pathBuf[MAX_PATH * 2] = {};
		DWORD pathSize = DWORD(std::size(pathBuf));
		if (QueryFullProcessImageNameW(hProc, 0, pathBuf, &pathSize) && pathSize > 0) {
			const QString fullPath = QString::fromWCharArray(pathBuf, int(pathSize));
			exeName = QFileInfo(fullPath).fileName();
		}
		CloseHandle(hProc);
	}
	if (exeName.isEmpty()) {
		return TRUE;
	}
	const QString lowerExe = exeName.toLower();
	if (lowerExe == u"textinputhost.exe"_q
		|| lowerExe == u"shellexperiencehost.exe"_q
		|| lowerExe == u"searchhost.exe"_q
		|| lowerExe == u"startmenuexperiencehost.exe"_q
		|| lowerExe == u"lockapp.exe"_q) {
		return TRUE;
	}

	ctx->seenPids.insert(pid);
	ctx->processes.push_back(AudioSourceProcess{
		.pid = pid,
		.exeName = exeName,
		.windowTitle = title,
	});
	return TRUE;
}

[[nodiscard]] std::vector<AudioSourceProcess> EnumerateAudioCandidateProcesses() {
	EnumAudioWindowsContext ctx;
	ctx.selfPid = GetCurrentProcessId();
	EnumWindows(&EnumAudioWindowProc, reinterpret_cast<LPARAM>(&ctx));

	const auto priorityScore = [](const QString &exeName) -> int {
		const QString lower = exeName.toLower();
		if (lower.contains(u"spotify"_q)
			|| lower.contains(u"vlc"_q)
			|| lower.contains(u"foobar"_q)
			|| lower.contains(u"mpv"_q)
			|| lower.contains(u"mpc"_q)
			|| lower.contains(u"music"_q)
			|| lower.contains(u"discord"_q)
			|| lower.contains(u"obs"_q)) {
			return 0;
		}
		if (lower.contains(u"chrome"_q)
			|| lower.contains(u"firefox"_q)
			|| lower.contains(u"msedge"_q)
			|| lower.contains(u"brave"_q)
			|| lower.contains(u"opera"_q)
			|| lower.contains(u"vivaldi"_q)) {
			return 1;
		}
		return 2;
	};

	std::sort(
		ctx.processes.begin(),
		ctx.processes.end(),
		[&](const AudioSourceProcess &a, const AudioSourceProcess &b) {
			const int pa = priorityScore(a.exeName);
			const int pb = priorityScore(b.exeName);
			if (pa != pb) {
				return pa < pb;
			}
			return a.exeName.compare(b.exeName, Qt::CaseInsensitive) < 0;
		});
	constexpr size_t kMaxListedProcesses = 25;
	if (ctx.processes.size() > kMaxListedProcesses) {
		ctx.processes.resize(kMaxListedProcesses);
	}
	return ctx.processes;
}

enum SparkProcessLoopbackMode : int32_t {
	SparkProcessLoopbackIncludeTree = 0,
	SparkProcessLoopbackExcludeTree = 1,
};

struct SparkAudioClientProcessLoopbackParams {
	DWORD targetProcessId = 0;
	SparkProcessLoopbackMode processLoopbackMode = SparkProcessLoopbackIncludeTree;
};

enum SparkAudioClientActivationType : int32_t {
	SparkAudioClientActivationDefault = 0,
	SparkAudioClientActivationProcessLoopback = 1,
};

struct SparkAudioClientActivationParams {
	SparkAudioClientActivationType activationType = SparkAudioClientActivationProcessLoopback;
	union {
		SparkAudioClientProcessLoopbackParams processLoopbackParams;
	};
};
static_assert(sizeof(SparkAudioClientActivationParams) == 12);

constexpr const wchar_t *kVirtualAudioDeviceProcessLoopback = L"VAD\\Process_Loopback";

using ActivateAudioInterfaceAsyncFn = HRESULT (STDAPICALLTYPE *)(
	LPCWSTR deviceInterfacePath,
	REFIID riid,
	PROPVARIANT *activationParams,
	IActivateAudioInterfaceCompletionHandler *completionHandler,
	IActivateAudioInterfaceAsyncOperation **activationOperation);

class ProcessLoopbackActivationHandler final
	: public IActivateAudioInterfaceCompletionHandler
	, public IAgileObject {
public:
	ProcessLoopbackActivationHandler()
		: _event(CreateEventW(nullptr, TRUE, FALSE, nullptr)) {
	}

	~ProcessLoopbackActivationHandler() {
		if (_event) {
			CloseHandle(_event);
		}
	}

	HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **ppv) override {
		if (!ppv) {
			return E_POINTER;
		}
		if (IsEqualIID(riid, __uuidof(IUnknown))
			|| IsEqualIID(riid, __uuidof(IActivateAudioInterfaceCompletionHandler))) {
			*ppv = static_cast<IActivateAudioInterfaceCompletionHandler*>(this);
			AddRef();
			return S_OK;
		}
		if (IsEqualIID(riid, __uuidof(IAgileObject))) {
			*ppv = static_cast<IAgileObject*>(this);
			AddRef();
			return S_OK;
		}
		*ppv = nullptr;
		return E_NOINTERFACE;
	}

	ULONG STDMETHODCALLTYPE AddRef() override {
		return InterlockedIncrement(&_refCount);
	}

	ULONG STDMETHODCALLTYPE Release() override {
		const ULONG count = InterlockedDecrement(&_refCount);
		if (count == 0) {
			delete this;
		}
		return count;
	}

	HRESULT STDMETHODCALLTYPE ActivateCompleted(
			IActivateAudioInterfaceAsyncOperation *operation) override {
		HRESULT activateHr = E_FAIL;
		Microsoft::WRL::ComPtr<IUnknown> unk;
		if (operation) {
			const HRESULT getHr = operation->GetActivateResult(&activateHr, &unk);
			if (FAILED(getHr)) {
				_resultHr = getHr;
			} else if (FAILED(activateHr)) {
				_resultHr = activateHr;
			} else if (unk) {
				_resultHr = unk.As(&_client);
			} else {
				_resultHr = E_NOINTERFACE;
			}
		} else {
			_resultHr = E_INVALIDARG;
		}
		if (_event) {
			SetEvent(_event);
		}
		return S_OK;
	}

	[[nodiscard]] bool wait(DWORD timeoutMs = 5000) const {
		return _event
			&& (WaitForSingleObject(_event, timeoutMs) == WAIT_OBJECT_0);
	}

	[[nodiscard]] HRESULT resultHr() const {
		return _resultHr;
	}

	[[nodiscard]] Microsoft::WRL::ComPtr<IAudioClient> client() const {
		return _client;
	}

private:
	volatile LONG _refCount = 1;
	HANDLE _event = nullptr;
	HRESULT _resultHr = E_PENDING;
	Microsoft::WRL::ComPtr<IAudioClient> _client;
};

[[nodiscard]] HRESULT TryActivateProcessLoopbackClient(
		DWORD targetPid,
		HMODULE &mmdevapiModule,
		Microsoft::WRL::ComPtr<IAudioClient> &outClient,
		WAVEFORMATEX &outFormat,
		HANDLE &outSampleReadyEvent) {
	outClient.Reset();
	outSampleReadyEvent = nullptr;
	if (targetPid == 0) {
		return E_INVALIDARG;
	}
	if (!mmdevapiModule) {
		mmdevapiModule = LoadLibraryW(L"Mmdevapi.dll");
	}
	if (!mmdevapiModule) {
		return E_NOINTERFACE;
	}
	const auto activateFn = reinterpret_cast<ActivateAudioInterfaceAsyncFn>(
		GetProcAddress(mmdevapiModule, "ActivateAudioInterfaceAsync"));
	if (!activateFn) {
		return E_NOTIMPL;
	}

	SparkAudioClientActivationParams params = {};
	params.activationType = SparkAudioClientActivationProcessLoopback;
	params.processLoopbackParams.targetProcessId = targetPid;
	params.processLoopbackParams.processLoopbackMode = SparkProcessLoopbackIncludeTree;

	PROPVARIANT prop = {};
	prop.vt = VT_BLOB;
	prop.blob.cbSize = sizeof(params);
	prop.blob.pBlobData = reinterpret_cast<BYTE*>(&params);

	Microsoft::WRL::ComPtr<ProcessLoopbackActivationHandler> handler;
	handler.Attach(new ProcessLoopbackActivationHandler());
	Microsoft::WRL::ComPtr<IActivateAudioInterfaceAsyncOperation> asyncOp;

	const HRESULT callHr = activateFn(
		kVirtualAudioDeviceProcessLoopback,
		__uuidof(IAudioClient),
		&prop,
		handler.Get(),
		&asyncOp);
	if (FAILED(callHr)) {
		return callHr;
	}
	if (!handler->wait(5000)) {
		return E_FAIL;
	}
	const HRESULT actHr = handler->resultHr();
	if (FAILED(actHr)) {
		return actHr;
	}
	auto client = handler->client();
	if (!client) {
		return E_NOINTERFACE;
	}

	HANDLE sampleEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
	if (!sampleEvent) {
		return E_OUTOFMEMORY;
	}

	WAVEFORMATEX wfx = {};
	wfx.wFormatTag = WAVE_FORMAT_PCM;
	wfx.nChannels = 2;
	wfx.nSamplesPerSec = kVoiceSampleRate;
	wfx.wBitsPerSample = 16;
	wfx.nBlockAlign = WORD(wfx.nChannels * (wfx.wBitsPerSample / 8));
	wfx.nAvgBytesPerSec = wfx.nSamplesPerSec * wfx.nBlockAlign;
	wfx.cbSize = 0;

	HRESULT hr = client->Initialize(
		AUDCLNT_SHAREMODE_SHARED,
		AUDCLNT_STREAMFLAGS_LOOPBACK | AUDCLNT_STREAMFLAGS_EVENTCALLBACK,
		0,
		0,
		&wfx,
		nullptr);
	if (SUCCEEDED(hr)) {
		hr = client->SetEventHandle(sampleEvent);
	}
	if (FAILED(hr)) {
		CloseHandle(sampleEvent);
		return hr;
	}

	outClient = std::move(client);
	outFormat = wfx;
	outSampleReadyEvent = sampleEvent;
	return S_OK;
}

[[nodiscard]] bool IsFloatWaveFormat(const WAVEFORMATEX *pwfx) {
	if (!pwfx) {
		return false;
	}
	if (pwfx->wFormatTag == WAVE_FORMAT_IEEE_FLOAT) {
		return true;
	}
	if (pwfx->wFormatTag == WAVE_FORMAT_EXTENSIBLE && pwfx->cbSize >= 22) {
		const auto *ext = reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(pwfx);
		return IsEqualGUID(ext->SubFormat, KSDATAFORMAT_SUBTYPE_IEEE_FLOAT) != 0;
	}
	return false;
}

void AppendWasapiFramesAsMonoFloat(
		const BYTE *data,
		UINT32 numFrames,
		int channels,
		int bitsPerSample,
		bool isFloat,
		std::vector<float> &out,
		float &outChunkPeak) {
	outChunkPeak = 0.0f;
	if (!data || numFrames == 0 || channels <= 0) {
		out.insert(out.end(), size_t(numFrames), 0.0f);
		return;
	}
	const size_t base = out.size();
	out.resize(base + size_t(numFrames), 0.0f);
	const float invCh = 1.0f / float(channels);

	if (isFloat && bitsPerSample == 32) {
		const auto *samples = reinterpret_cast<const float*>(data);
		for (UINT32 f = 0; f < numFrames; ++f) {
			float sum = 0.0f;
			for (int c = 0; c < channels; ++c) {
				sum += samples[f * UINT32(channels) + UINT32(c)];
			}
			const float mono = std::clamp(sum * invCh, -1.0f, 1.0f);
			out[base + size_t(f)] = mono;
			outChunkPeak = std::max(outChunkPeak, std::abs(mono));
		}
		return;
	}
	if (!isFloat && bitsPerSample == 16) {
		const auto *samples = reinterpret_cast<const int16_t*>(data);
		for (UINT32 f = 0; f < numFrames; ++f) {
			float sum = 0.0f;
			for (int c = 0; c < channels; ++c) {
				sum += float(samples[f * UINT32(channels) + UINT32(c)]) / 32768.0f;
			}
			const float mono = std::clamp(sum * invCh, -1.0f, 1.0f);
			out[base + size_t(f)] = mono;
			outChunkPeak = std::max(outChunkPeak, std::abs(mono));
		}
		return;
	}
	if (!isFloat && bitsPerSample == 32) {
		const auto *samples = reinterpret_cast<const int32_t*>(data);
		for (UINT32 f = 0; f < numFrames; ++f) {
			float sum = 0.0f;
			for (int c = 0; c < channels; ++c) {
				sum += float(double(samples[f * UINT32(channels) + UINT32(c)]) / 2147483648.0);
			}
			const float mono = std::clamp(sum * invCh, -1.0f, 1.0f);
			out[base + size_t(f)] = mono;
			outChunkPeak = std::max(outChunkPeak, std::abs(mono));
		}
		return;
	}
	if (!isFloat && bitsPerSample == 24) {
		const int stride = channels * 3;
		for (UINT32 f = 0; f < numFrames; ++f) {
			const BYTE *framePtr = data + size_t(f) * size_t(stride);
			float sum = 0.0f;
			for (int c = 0; c < channels; ++c) {
				const BYTE *p = framePtr + size_t(c) * 3;
				int32_t val = int32_t(p[0])
					| (int32_t(p[1]) << 8)
					| (int32_t(int8_t(p[2])) << 16);
				sum += float(val) / 8388608.0f;
			}
			const float mono = std::clamp(sum * invCh, -1.0f, 1.0f);
			out[base + size_t(f)] = mono;
			outChunkPeak = std::max(outChunkPeak, std::abs(mono));
		}
	}
}
#endif // Q_OS_WIN

struct LoopbackRecorderState {
	std::atomic<bool> stopFlag{ false };
	std::atomic<bool> recording{ false };
	std::atomic<bool> maxReached{ false };
	std::atomic<bool> fallbackToSystemMix{ false };
	std::atomic<bool> micUnavailable{ false };
	std::atomic<float> peakLevel{ 0.0f };
	std::atomic<int64_t> recordedSamples{ 0 };
	std::atomic<int> sampleRate{ kVoiceSampleRate };
	std::mutex mutex;
	std::vector<float> pcm;
	QString error;
	std::thread worker;

	~LoopbackRecorderState() {
		stopFlag.store(true, std::memory_order_release);
		if (worker.joinable()) {
			worker.join();
		}
	}
};

#endif // SPARK_DESKTOP_BUILD

} // namespace

VoiceTranscodeResult transcodeAudioFileToVoice(
		const QString &filePath,
		const VoiceTranscodeOptions &options) {
	VoiceTranscodeResult res;
	if (filePath.trimmed().isEmpty()) {
		res.error = Spark::Tr(
			"Audio file path is empty.",
			"Путь к аудиофайлу пуст.",
			"Audiodateipfad ist leer.");
		return res;
	}

	FFmpeg::ReadFileWrap wrap;
	wrap.file.setFileName(filePath);
	if (!wrap.file.open(QIODevice::ReadOnly)) {
		res.error = Spark::Tr(
			"Failed to open audio file.",
			"Не удалось открыть аудиофайл.",
			"Audiodatei konnte nicht geöffnet werden.");
		return res;
	}
	auto fmt = FFmpeg::MakeFormatPointer(
		&wrap,
		&FFmpeg::ReadFileWrap::Read,
		nullptr,
		&FFmpeg::ReadFileWrap::Seek);
	if (!fmt) {
		res.error = Spark::Tr(
			"Failed to demux audio file.",
			"Не удалось прочитать контейнер аудиофайла.",
			"Audiodatei konnte nicht demultiplext werden.");
		return res;
	}

	std::vector<float> pcm;
	if (!DecodeAudioStreamTo48kMonoFloat(fmt.get(), pcm, &res.error)) {
		return res;
	}
	return ProcessPcmAndEncodeVoice(std::move(pcm), options);
}

VoiceTranscodeResult postProcessVoiceBytes(
		const QByteArray &oggBytes,
		bool trimSilence,
		int pitchSemitones) {
	VoiceTranscodeResult res;
	std::vector<float> pcm;
	if (!DecodeAudioBytesTo48kMonoFloat(oggBytes, pcm, &res.error)) {
		return res;
	}
	return ProcessPcmAndEncodeVoice(
		std::move(pcm),
		VoiceTranscodeOptions{
			.trimSilence = trimSilence,
			.pitchSemitones = pitchSemitones,
		});
}

QImage extractVideoPreviewFrame(
		const QString &filePath,
		double atSeconds,
		double cropZoom,
		double cropOffsetX,
		double cropOffsetY) {
	if (filePath.trimmed().isEmpty()) {
		return {};
	}
	FFmpeg::ReadFileWrap wrap;
	wrap.file.setFileName(filePath);
	if (!wrap.file.open(QIODevice::ReadOnly)) {
		return {};
	}
	auto fmt = FFmpeg::MakeFormatPointer(
		&wrap,
		&FFmpeg::ReadFileWrap::Read,
		nullptr,
		&FFmpeg::ReadFileWrap::Seek);
	if (!fmt || avformat_find_stream_info(fmt.get(), nullptr) < 0) {
		return {};
	}

	const int vIdx = av_find_best_stream(
		fmt.get(),
		AVMEDIA_TYPE_VIDEO,
		-1,
		-1,
		nullptr,
		0);
	if (vIdx < 0) {
		return {};
	}
	AVStream *vStream = fmt->streams[vIdx];
	auto dec = FFmpeg::MakeCodecPointer({ .stream = vStream });
	if (!dec) {
		return {};
	}
	const int rotation = FFmpeg::ReadRotationFromMetadata(vStream);
	const int64_t baseUsec = (fmt->start_time != AV_NOPTS_VALUE)
		? fmt->start_time
		: 0;
	const int64_t targetUsec = baseUsec
		+ std::llround(std::max(0.0, atSeconds) * 1'000'000.0);

	if (atSeconds > 0.0) {
		av_seek_frame(fmt.get(), -1, targetUsec, AVSEEK_FLAG_BACKWARD);
		avcodec_flush_buffers(dec.get());
	}

	auto frame = FFmpeg::MakeFramePointer();
	if (!frame) {
		return {};
	}
	FFmpeg::Packet pkt;
	FFmpeg::SwscalePointer toBgraSws;
	QImage bgraStorage;
	QImage fallbackImage;

	const auto inspectDecoded = [&]() -> QImage {
		while (avcodec_receive_frame(dec.get(), frame.get()) == 0) {
			const int64_t ts = (frame->best_effort_timestamp != AV_NOPTS_VALUE)
				? frame->best_effort_timestamp
				: frame->pts;
			const int64_t ptsUsec = (ts != AV_NOPTS_VALUE)
				? av_rescale_q(ts, vStream->time_base, AVRational{ 1, 1'000'000 })
				: targetUsec;
			QImage square = FrameToCenteredSquareBgra(
				frame.get(),
				rotation,
				kDefaultSquareSize,
				toBgraSws,
				bgraStorage,
				cropZoom,
				cropOffsetX,
				cropOffsetY);
			av_frame_unref(frame.get());
			if (!square.isNull()) {
				fallbackImage = square;
				if (atSeconds <= 0.0 || ptsUsec >= targetUsec) {
					return square;
				}
			}
		}
		return {};
	};

	while (av_read_frame(fmt.get(), &pkt.fields()) >= 0) {
		if (pkt.fields().stream_index == vIdx) {
			if (avcodec_send_packet(dec.get(), &pkt.fields()) >= 0) {
				if (QImage img = inspectDecoded(); !img.isNull()) {
					av_packet_unref(&pkt.fields());
					return img;
				}
			}
		}
		av_packet_unref(&pkt.fields());
	}
	avcodec_send_packet(dec.get(), nullptr);
	if (QImage img = inspectDecoded(); !img.isNull()) {
		return img;
	}
	return fallbackImage;
}

RoundVideoTranscodeResult transcodeVideoFileToRoundCircle(
		const QString &filePath,
		const RoundVideoTranscodeOptions &options) {
	RoundVideoTranscodeResult res;
	if (filePath.trimmed().isEmpty()) {
		res.error = Spark::Tr(
			"Video file path is empty.",
			"Путь к видеофайлу пуст.",
			"Videodateipfad ist leer.");
		return res;
	}

	const int targetSize = std::max(
		64,
		((options.squareSize > 0) ? options.squareSize : kDefaultSquareSize) & ~1);
	const double startSec = std::max(0.0, options.trimStartSec);
	const double maxDurSec = std::clamp(options.maxDurationSec, 1.0, 59.0);
	const int64_t maxDurUsec = std::llround(maxDurSec * 1'000'000.0);

	FFmpeg::ReadFileWrap readWrap;
	readWrap.file.setFileName(filePath);
	if (!readWrap.file.open(QIODevice::ReadOnly)) {
		res.error = Spark::Tr(
			"Failed to open video file.",
			"Не удалось открыть видеофайл.",
			"Videodatei konnte nicht geöffnet werden.");
		return res;
	}
	auto inFmt = FFmpeg::MakeFormatPointer(
		&readWrap,
		&FFmpeg::ReadFileWrap::Read,
		nullptr,
		&FFmpeg::ReadFileWrap::Seek);
	if (!inFmt) {
		res.error = Spark::Tr(
			"Failed to demux video file.",
			"Не удалось разобрать видеоконтейнер.",
			"Videodatei konnte nicht demultiplext werden.");
		return res;
	}
	if (const auto err = FFmpeg::AvErrorWrap(avformat_find_stream_info(inFmt.get(), nullptr))) {
		res.error = err.text();
		return res;
	}

	const int vIdx = av_find_best_stream(
		inFmt.get(),
		AVMEDIA_TYPE_VIDEO,
		-1,
		-1,
		nullptr,
		0);
	if (vIdx < 0) {
		res.error = Spark::Tr(
			"No video stream found in file.",
			"Видеопоток в файле не найден.",
			"Kein Videostream in der Datei gefunden.");
		return res;
	}
	AVStream *inVStream = inFmt->streams[vIdx];
	auto vDec = FFmpeg::MakeCodecPointer({ .stream = inVStream });
	if (!vDec) {
		res.error = Spark::Tr(
			"Failed to initialize video decoder.",
			"Не удалось инициализировать видеодекодер.",
			"Videodecoder konnte nicht initialisiert werden.");
		return res;
	}
	const int rotation = FFmpeg::ReadRotationFromMetadata(inVStream);

	const int aIdx = options.muteAudio
		? -1
		: av_find_best_stream(inFmt.get(), AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);
	FFmpeg::CodecPointer aDec;
	AVStream *inAStream = nullptr;
	if (aIdx >= 0) {
		inAStream = inFmt->streams[aIdx];
		aDec = FFmpeg::MakeCodecPointer({ .stream = inAStream });
	}

	FFmpeg::WriteBytesWrap writeWrap;
	auto outFmt = FFmpeg::MakeWriteFormatPointer(
		static_cast<void*>(&writeWrap),
		nullptr,
		&FFmpeg::WriteBytesWrap::Write,
		&FFmpeg::WriteBytesWrap::Seek,
		"mp4"_q);
	if (!outFmt) {
		res.error = Spark::Tr(
			"MP4 muxer unavailable.",
			"Мультиплексор MP4 недоступен.",
			"MP4-Muxer nicht verfügbar.");
		return res;
	}

	const AVCodec *vCodec = avcodec_find_encoder_by_name("libopenh264");
	if (!vCodec) {
		vCodec = avcodec_find_encoder(AV_CODEC_ID_H264);
	}
	if (!vCodec) {
		res.error = Spark::Tr(
			"H.264 encoder unavailable.",
			"Кодер H.264 недоступен.",
			"H.264-Encoder nicht verfügbar.");
		return res;
	}
	AVStream *outVStream = avformat_new_stream(outFmt.get(), vCodec);
	if (!outVStream) {
		return res;
	}
	auto vEnc = FFmpeg::CodecPointer(avcodec_alloc_context3(vCodec));
	if (!vEnc) {
		return res;
	}
	vEnc->codec_id = vCodec->id;
	vEnc->codec_type = AVMEDIA_TYPE_VIDEO;
	vEnc->width = targetSize;
	vEnc->height = targetSize;
	vEnc->time_base = AVRational{ 1, kRoundVideoFps };
	vEnc->framerate = AVRational{ kRoundVideoFps, 1 };
	vEnc->pix_fmt = AV_PIX_FMT_YUV420P;
	vEnc->bit_rate = kRoundVideoBitRate;
	vEnc->gop_size = kRoundVideoFps;
	vEnc->max_b_frames = 0;
	if (outFmt->oformat->flags & AVFMT_GLOBALHEADER) {
		vEnc->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
	}
	if (vCodec->name && std::strcmp(vCodec->name, "libx264") == 0) {
		av_opt_set(vEnc->priv_data, "preset", "veryfast", 0);
		av_opt_set(vEnc->priv_data, "tune", "zerolatency", 0);
	}
	if (const auto err = FFmpeg::AvErrorWrap(avcodec_open2(vEnc.get(), vCodec, nullptr))) {
		res.error = err.text();
		return res;
	}
	if (const auto err = FFmpeg::AvErrorWrap(
			avcodec_parameters_from_context(outVStream->codecpar, vEnc.get()))) {
		res.error = err.text();
		return res;
	}
	outVStream->time_base = vEnc->time_base;

	const AVCodec *aCodec = avcodec_find_encoder(AV_CODEC_ID_AAC);
	if (!aCodec) {
		res.error = Spark::Tr(
			"AAC encoder unavailable.",
			"Кодер AAC недоступен.",
			"AAC-Encoder nicht verfügbar.");
		return res;
	}
	AVStream *outAStream = avformat_new_stream(outFmt.get(), aCodec);
	if (!outAStream) {
		return res;
	}
	auto aEnc = FFmpeg::CodecPointer(avcodec_alloc_context3(aCodec));
	if (!aEnc) {
		return res;
	}
	aEnc->sample_fmt = AV_SAMPLE_FMT_FLTP;
	aEnc->bit_rate = kRoundAudioBitRate;
	aEnc->sample_rate = kVoiceSampleRate;
	aEnc->ch_layout = AV_CHANNEL_LAYOUT_MONO;
	aEnc->time_base = AVRational{ 1, kVoiceSampleRate };
	if (outFmt->oformat->flags & AVFMT_GLOBALHEADER) {
		aEnc->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
	}
	if (const auto err = FFmpeg::AvErrorWrap(avcodec_open2(aEnc.get(), aCodec, nullptr))) {
		res.error = err.text();
		return res;
	}
	if (const auto err = FFmpeg::AvErrorWrap(
			avcodec_parameters_from_context(outAStream->codecpar, aEnc.get()))) {
		res.error = err.text();
		return res;
	}
	outAStream->time_base = aEnc->time_base;

	if (const auto err = FFmpeg::AvErrorWrap(avformat_write_header(outFmt.get(), nullptr))) {
		res.error = err.text();
		return res;
	}

	const int64_t fileStartUsec = (inFmt->start_time != AV_NOPTS_VALUE)
		? inFmt->start_time
		: 0;
	const int64_t clipOriginUsec = fileStartUsec + std::llround(startSec * 1'000'000.0);
	if (startSec > 0.0) {
		av_seek_frame(inFmt.get(), -1, clipOriginUsec, AVSEEK_FLAG_BACKWARD);
		avcodec_flush_buffers(vDec.get());
		if (aDec) {
			avcodec_flush_buffers(aDec.get());
		}
	}

	auto outVFrame = FFmpeg::MakeFramePointer();
	if (!outVFrame) {
		return res;
	}
	outVFrame->format = AV_PIX_FMT_YUV420P;
	outVFrame->width = targetSize;
	outVFrame->height = targetSize;
	if (av_frame_get_buffer(outVFrame.get(), 0) < 0) {
		return res;
	}

	auto decFrame = FFmpeg::MakeFramePointer();
	if (!decFrame) {
		return res;
	}
	FFmpeg::SwscalePointer toBgraSws;
	FFmpeg::SwscalePointer toYuvSws;
	FFmpeg::SwresamplePointer aSwr;
	QImage bgraStorage;
	QImage lastSquareBgra;

	const int64_t maxOutFrames = std::max<int64_t>(
		1,
		std::llround(maxDurSec * double(kRoundVideoFps)));
	int64_t encodedVideoFrames = 0;
	bool videoDone = false;
	bool audioDone = (!aDec);

	std::vector<float> audioPcm;
	const size_t maxAudioSamples = size_t(std::llround(maxDurSec * double(kVoiceSampleRate)));

	const auto writeEncodedPackets = [&](
			AVCodecContext *encCtx,
			AVStream *stream) -> bool {
		FFmpeg::Packet outPkt;
		while (true) {
			const int rc = avcodec_receive_packet(encCtx, &outPkt.fields());
			if (rc == AVERROR(EAGAIN) || rc == AVERROR_EOF) {
				return true;
			}
			if (rc < 0) {
				res.error = FFmpeg::AvErrorWrap(rc).text();
				return false;
			}
			av_packet_rescale_ts(&outPkt.fields(), encCtx->time_base, stream->time_base);
			outPkt.fields().stream_index = stream->index;
			const int wrc = av_interleaved_write_frame(outFmt.get(), &outPkt.fields());
			av_packet_unref(&outPkt.fields());
			if (wrc < 0) {
				res.error = FFmpeg::AvErrorWrap(wrc).text();
				return false;
			}
		}
	};

	const auto encodeSquareBgra = [&](const QImage &squareBgra, int64_t framePts) -> bool {
		if (av_frame_make_writable(outVFrame.get()) < 0) {
			return false;
		}
		toYuvSws = FFmpeg::MakeSwscalePointer(
			QSize(targetSize, targetSize),
			AV_PIX_FMT_BGRA,
			QSize(targetSize, targetSize),
			AV_PIX_FMT_YUV420P,
			&toYuvSws);
		if (!toYuvSws) {
			return false;
		}
		const uint8_t *srcSlice[1] = { squareBgra.constBits() };
		int srcStride[1] = { int(squareBgra.bytesPerLine()) };
		sws_scale(
			toYuvSws.get(),
			srcSlice,
			srcStride,
			0,
			targetSize,
			outVFrame->data,
			outVFrame->linesize);
		outVFrame->pts = framePts;
		if (const auto err = FFmpeg::AvErrorWrap(
				avcodec_send_frame(vEnc.get(), outVFrame.get()))) {
			res.error = err.text();
			return false;
		}
		return writeEncodedPackets(vEnc.get(), outVStream);
	};

	const auto drainVideoDecoder = [&]() -> bool {
		while (!videoDone) {
			const int rc = avcodec_receive_frame(vDec.get(), decFrame.get());
			if (rc == AVERROR(EAGAIN) || rc == AVERROR_EOF) {
				break;
			}
			if (rc < 0) {
				break;
			}
			const int64_t ts = (decFrame->best_effort_timestamp != AV_NOPTS_VALUE)
				? decFrame->best_effort_timestamp
				: decFrame->pts;
			const int64_t ptsUsec = (ts != AV_NOPTS_VALUE)
				? av_rescale_q(ts, inVStream->time_base, AVRational{ 1, 1'000'000 })
				: clipOriginUsec;

			if (ptsUsec < clipOriginUsec) {
				lastSquareBgra = FrameToCenteredSquareBgra(
					decFrame.get(),
					rotation,
					targetSize,
					toBgraSws,
					bgraStorage,
					options.cropZoom,
					options.cropOffsetX,
					options.cropOffsetY);
				av_frame_unref(decFrame.get());
				continue;
			}

			const int64_t relUsec = ptsUsec - clipOriginUsec;
			if (relUsec >= maxDurUsec || encodedVideoFrames >= maxOutFrames) {
				videoDone = true;
				av_frame_unref(decFrame.get());
				break;
			}

			QImage currentSquare = FrameToCenteredSquareBgra(
				decFrame.get(),
				rotation,
				targetSize,
				toBgraSws,
				bgraStorage,
				options.cropZoom,
				options.cropOffsetX,
				options.cropOffsetY);
			av_frame_unref(decFrame.get());
			if (currentSquare.isNull()) {
				continue;
			}
			if (res.previewFrame.isNull()) {
				res.previewFrame = currentSquare;
			}
			const int64_t targetFrameIdx = std::min<int64_t>(
				maxOutFrames - 1,
				(relUsec * int64_t(kRoundVideoFps)) / 1'000'000LL);
			while (encodedVideoFrames <= targetFrameIdx) {
				const QImage &frameToWrite = (encodedVideoFrames < targetFrameIdx
					&& !lastSquareBgra.isNull())
					? lastSquareBgra
					: currentSquare;
				if (!encodeSquareBgra(frameToWrite, encodedVideoFrames)) {
					return false;
				}
				++encodedVideoFrames;
			}
			lastSquareBgra = std::move(currentSquare);
		}
		return true;
	};

	const auto drainAudioDecoder = [&]() -> bool {
		if (!aDec || audioDone) {
			return true;
		}
		AVChannelLayout monoLayout = AV_CHANNEL_LAYOUT_MONO;
		while (!audioDone) {
			const int rc = avcodec_receive_frame(aDec.get(), decFrame.get());
			if (rc == AVERROR(EAGAIN) || rc == AVERROR_EOF) {
				break;
			}
			if (rc < 0) {
				break;
			}
			const int64_t ts = (decFrame->best_effort_timestamp != AV_NOPTS_VALUE)
				? decFrame->best_effort_timestamp
				: decFrame->pts;
			const int64_t ptsUsec = (ts != AV_NOPTS_VALUE)
				? av_rescale_q(ts, inAStream->time_base, AVRational{ 1, 1'000'000 })
				: clipOriginUsec;
			const int inRate = (decFrame->sample_rate > 0)
				? decFrame->sample_rate
				: aDec->sample_rate;
			const int64_t frameDurUsec = (inRate > 0)
				? (int64_t(decFrame->nb_samples) * 1'000'000LL) / int64_t(inRate)
				: 0;
			if (ptsUsec + frameDurUsec <= clipOriginUsec) {
				av_frame_unref(decFrame.get());
				continue;
			}
			if (ptsUsec - clipOriginUsec >= maxDurUsec) {
				audioDone = true;
				av_frame_unref(decFrame.get());
				break;
			}

			AVChannelLayout frameLayout = {};
			if (decFrame->ch_layout.nb_channels > 0
				&& decFrame->ch_layout.order != AV_CHANNEL_ORDER_UNSPEC) {
				av_channel_layout_copy(&frameLayout, &decFrame->ch_layout);
			} else {
				av_channel_layout_default(
					&frameLayout,
					std::max(1, decFrame->ch_layout.nb_channels));
			}
			aSwr = FFmpeg::MakeSwresamplePointer(
				&frameLayout,
				AVSampleFormat(decFrame->format),
				inRate,
				&monoLayout,
				AV_SAMPLE_FMT_FLT,
				kVoiceSampleRate,
				&aSwr);
			av_channel_layout_uninit(&frameLayout);
			if (!aSwr) {
				av_frame_unref(decFrame.get());
				return false;
			}
			const int cap = swr_get_out_samples(aSwr.get(), decFrame->nb_samples) + 32;
			std::vector<float> tmp(size_t(std::max(cap, 32)), 0.0f);
			uint8_t *outPtr = reinterpret_cast<uint8_t*>(tmp.data());
			const int produced = swr_convert(
				aSwr.get(),
				&outPtr,
				int(tmp.size()),
				const_cast<const uint8_t**>(decFrame->extended_data),
				decFrame->nb_samples);
			av_frame_unref(decFrame.get());
			if (produced > 0) {
				size_t skip = 0;
				if (ptsUsec < clipOriginUsec) {
					skip = size_t(((clipOriginUsec - ptsUsec) * int64_t(kVoiceSampleRate))
						/ 1'000'000LL);
				}
				if (skip < size_t(produced)) {
					const size_t avail = size_t(produced) - skip;
					const size_t room = (audioPcm.size() < maxAudioSamples)
						? (maxAudioSamples - audioPcm.size())
						: 0;
					const size_t take = std::min(avail, room);
					audioPcm.insert(
						audioPcm.end(),
						tmp.begin() + skip,
						tmp.begin() + skip + take);
					if (audioPcm.size() >= maxAudioSamples) {
						audioDone = true;
					}
				}
			}
		}
		return true;
	};

	FFmpeg::Packet pkt;
	while (!(videoDone && audioDone) && av_read_frame(inFmt.get(), &pkt.fields()) >= 0) {
		const int sIdx = pkt.fields().stream_index;
		if (sIdx == vIdx && !videoDone) {
			if (avcodec_send_packet(vDec.get(), &pkt.fields()) >= 0) {
				if (!drainVideoDecoder()) {
					av_packet_unref(&pkt.fields());
					return res;
				}
			}
		} else if (sIdx == aIdx && aDec && !audioDone) {
			if (avcodec_send_packet(aDec.get(), &pkt.fields()) >= 0) {
				if (!drainAudioDecoder()) {
					av_packet_unref(&pkt.fields());
					return res;
				}
			}
		}
		av_packet_unref(&pkt.fields());
	}

	if (!videoDone) {
		avcodec_send_packet(vDec.get(), nullptr);
		if (!drainVideoDecoder()) {
			return res;
		}
		if (encodedVideoFrames == 0 && !lastSquareBgra.isNull()) {
			res.previewFrame = lastSquareBgra;
			if (!encodeSquareBgra(lastSquareBgra, 0)) {
				return res;
			}
			encodedVideoFrames = 1;
		}
	}
	if (aDec && !audioDone) {
		avcodec_send_packet(aDec.get(), nullptr);
		if (!drainAudioDecoder()) {
			return res;
		}
	}

	if (encodedVideoFrames <= 0) {
		res.error = Spark::Tr(
			"No video frames could be decoded in the selected range.",
			"Не удалось декодировать видеокадры в выбранном диапазоне.",
			"Im ausgewählten Bereich konnten keine Videobilder dekodiert werden.");
		return res;
	}

	// Flush video encoder.
	if (const auto err = FFmpeg::AvErrorWrap(avcodec_send_frame(vEnc.get(), nullptr))) {
		res.error = err.text();
		return res;
	}
	if (!writeEncodedPackets(vEnc.get(), outVStream)) {
		return res;
	}

	// Prepare audio PCM matching encoded video duration (silent if muted or absent).
	const size_t targetAudioSamples = size_t(
		(encodedVideoFrames * int64_t(kVoiceSampleRate)) / int64_t(kRoundVideoFps));
	if (options.muteAudio || !aDec) {
		audioPcm.assign(targetAudioSamples, 0.0f);
		res.waveform = QVector<uchar>(kWaveformSamplesCount, uchar(0));
	} else {
		res.waveform = ComputeWaveformFromFloatPcm(audioPcm);
		audioPcm.resize(targetAudioSamples, 0.0f);
	}

	const int aFrameSamples = (aEnc->frame_size > 0) ? aEnc->frame_size : 1024;
	auto outAFrame = FFmpeg::MakeFramePointer();
	if (!outAFrame) {
		return res;
	}
	outAFrame->format = AV_SAMPLE_FMT_FLTP;
	av_channel_layout_copy(&outAFrame->ch_layout, &aEnc->ch_layout);
	outAFrame->sample_rate = kVoiceSampleRate;
	outAFrame->nb_samples = aFrameSamples;
	if (av_frame_get_buffer(outAFrame.get(), 0) < 0) {
		return res;
	}

	size_t aOff = 0;
	int64_t aPts = 0;
	while (aOff < audioPcm.size()) {
		if (av_frame_make_writable(outAFrame.get()) < 0) {
			return res;
		}
		const size_t chunk = std::min(size_t(aFrameSamples), audioPcm.size() - aOff);
		auto *dst = reinterpret_cast<float*>(outAFrame->data[0]);
		std::memcpy(dst, audioPcm.data() + aOff, chunk * sizeof(float));
		if (chunk < size_t(aFrameSamples)) {
			std::fill(dst + chunk, dst + aFrameSamples, 0.0f);
		}
		outAFrame->nb_samples = aFrameSamples;
		outAFrame->pts = aPts;
		aPts += aFrameSamples;
		aOff += chunk;
		if (const auto err = FFmpeg::AvErrorWrap(
				avcodec_send_frame(aEnc.get(), outAFrame.get()))) {
			res.error = err.text();
			return res;
		}
		if (!writeEncodedPackets(aEnc.get(), outAStream)) {
			return res;
		}
	}

	if (const auto err = FFmpeg::AvErrorWrap(avcodec_send_frame(aEnc.get(), nullptr))) {
		res.error = err.text();
		return res;
	}
	if (!writeEncodedPackets(aEnc.get(), outAStream)) {
		return res;
	}

	if (const auto err = FFmpeg::AvErrorWrap(av_write_trailer(outFmt.get()))) {
		res.error = err.text();
		return res;
	}

	res.durationMs = std::max(
		1,
		int((encodedVideoFrames * 1000LL) / int64_t(kRoundVideoFps)));
	res.mp4Bytes = std::move(writeWrap.content);
	res.ok = !res.mp4Bytes.isEmpty();
	return res;
}

#if defined(SPARK_DESKTOP_BUILD)

void ShowMediaCircleVoiceStudioBox(
		Window::SessionController *controller,
		PeerData *targetPeer,
		qint64 topicRootMsgId) {
	if (!controller) {
		return;
	}
	const auto weakCtrl = base::make_weak(controller);
	const auto weakSession = base::make_weak(&controller->session());
	const ::PeerId targetPeerId = targetPeer
		? targetPeer->id
		: controller->session().user()->id;

	auto box = Box([=](not_null<::Ui::GenericBox*> box) {
		box->setWidth(st::boxWideWidth);
		box->setTitle(Spark::TrValue(
			"Media & Circle Studio",
			"Студия голоса и видеокружков",
			"Sprach- & Videokreis-Studio"));

		struct StudioState {
			bool isVideoMode = false;
			bool busy = false;
			QString audioPath;
			double audioDurationSec = 0.0;
			double audioTrimStart = 0.0;
			double audioTrimEnd = 0.0;
			bool trimSilence = false;
			int pitchSemitones = 0;

			QString videoPath;
			double videoDurationSec = 0.0;
			double videoStartOffset = 0.0;
			int videoMaxDurationSec = 59;
			bool muteAudio = false;
			int previewGeneration = 0;

			rpl::variable<QString> audioFileText;
			rpl::variable<QString> trimStartText;
			rpl::variable<QString> trimEndText;
			rpl::variable<QString> pitchText;
			rpl::variable<QString> videoFileText;
			rpl::variable<QString> videoOffsetText;
			rpl::variable<QString> videoDurationText;
			rpl::variable<QString> statusText;
		};
		const auto st = std::make_shared<StudioState>();
		st->audioFileText = Spark::Tr(
			"No audio file selected",
			"Аудиофайл не выбран",
			"Keine Audiodatei ausgewählt");
		st->trimStartText = Spark::Tr(
			"Trim Start: 0.0s",
			"Начало: 0.0 с",
			"Start: 0.0s");
		st->trimEndText = Spark::Tr(
			"Trim End: Full",
			"Конец: до конца",
			"Ende: Voll");
		st->pitchText = Spark::Tr(
			"Pitch: 0 st",
			"Тон: 0 пт",
			"Tonhöhe: 0 HT");
		st->videoFileText = Spark::Tr(
			"No video file selected",
			"Видеофайл не выбран",
			"Keine Videodatei ausgewählt");
		st->videoOffsetText = Spark::Tr(
			"Start Offset: 0.0s",
			"Смещение начала: 0.0 с",
			"Startversatz: 0.0s");
		st->videoDurationText = Spark::Tr(
			"Max Duration: 59s",
			"Макс. длительность: 59 с",
			"Max. Dauer: 59s");

		const auto modeTabs = box->addRow(
			object_ptr<::Ui::SettingsSlider>(box, st::settingsSlider),
			st::settingsBigScalePadding);
		modeTabs->addSection(Spark::Tr(
			"Voice Note",
			"Голосовое",
			"Sprachnachricht"));
		modeTabs->addSection(Spark::Tr(
			"Round Video Circle",
			"Видеокружок",
			"Runder Videokreis"));
		modeTabs->setActiveSectionFast(0);

		const auto audioWrap = box->addRow(
			object_ptr<::Ui::SlideWrap<::Ui::VerticalLayout>>(
				box,
				object_ptr<::Ui::VerticalLayout>(box)),
			style::margins());
		const auto videoWrap = box->addRow(
			object_ptr<::Ui::SlideWrap<::Ui::VerticalLayout>>(
				box,
				object_ptr<::Ui::VerticalLayout>(box)),
			style::margins());
		audioWrap->toggle(true, anim::type::instant);
		videoWrap->toggle(false, anim::type::instant);

		// --- Audio Voice Note Panel ---
		const auto audioPanel = audioWrap->entity();
		::Ui::AddSkip(audioPanel);
		::Ui::AddSubsectionTitle(
			audioPanel,
			Spark::TrValue(
				"Voice Note Transcoder",
				"Конвертер голосовых сообщений",
				"Sprachnachricht-Konverter"));

		::Settings::AddButtonWithIcon(
			audioPanel,
			Spark::TrValue(
				"Choose Audio File...",
				"Выбрать аудиофайл...",
				"Audiodatei auswählen..."),
			st::settingsButton,
			{ &st::menuIconSoundAdd }
		)->setClickedCallback([=] {
			if (st->busy) {
				return;
			}
			const auto filter = Spark::Tr(
				"Audio Files (*.mp3 *.wav *.flac *.m4a *.ogg *.opus);;",
				"Аудиофайлы (*.mp3 *.wav *.flac *.m4a *.ogg *.opus);;",
				"Audiodateien (*.mp3 *.wav *.flac *.m4a *.ogg *.opus);;")
				+ ::FileDialog::AllFilesFilter();
			::FileDialog::GetOpenPath(
				QPointer<QWidget>(box.get()),
				Spark::Tr(
					"Select Audio File",
					"Выберите аудиофайл",
					"Audiodatei auswählen"),
				filter,
				[weakBox = base::make_weak(box.get()), st](::FileDialog::OpenResult &&res) {
					if (res.paths.isEmpty() || res.paths.front().isEmpty()) {
						return;
					}
					const auto path = res.paths.front();
					st->audioPath = path;
					st->audioTrimStart = 0.0;
					st->audioTrimEnd = 0.0;
					st->audioFileText = QFileInfo(path).fileName();
					st->statusText = Spark::Tr(
						"Inspecting audio...",
						"Анализ аудио...",
						"Audio wird analysiert...");
					crl::async([weakBox, st, path] {
						const double dur = ProbeMediaDurationSec(path);
						crl::on_main(weakBox, [=] {
							if (!weakBox || st->audioPath != path) {
								return;
							}
							st->audioDurationSec = dur;
							st->audioFileText = (dur > 0.0)
								? (QFileInfo(path).fileName() + u" ("_q + FormatSecLabel(dur) + u")"_q)
								: QFileInfo(path).fileName();
							st->statusText = QString();
						});
					});
				});
		});

		audioPanel->add(
			object_ptr<::Ui::FlatLabel>(audioPanel, st->audioFileText.value(), st::boxDividerLabel),
			st::boxRowPadding);

		audioPanel->add(
			object_ptr<::Ui::FlatLabel>(audioPanel, st->trimStartText.value(), st::boxLabel),
			st::boxRowPadding);
		const auto trimStartSlider = audioPanel->add(
			object_ptr<::Ui::MediaSlider>(audioPanel, st::autoDownloadLimitSlider),
			st::boxRowPadding);
		trimStartSlider->resize(st::autoDownloadLimitSlider.seekSize);
		trimStartSlider->setAlwaysDisplayMarker(true);
		trimStartSlider->setValue(0.0);
		trimStartSlider->setChangeProgressCallback([=](float64 v) {
			const double sec = (st->audioDurationSec > 0.0) ? (v * st->audioDurationSec) : 0.0;
			st->audioTrimStart = sec;
			st->trimStartText = Spark::Tr(
				"Trim Start: %1",
				"Начало: %1",
				"Start: %1").arg(FormatSecLabel(sec));
		});

		audioPanel->add(
			object_ptr<::Ui::FlatLabel>(audioPanel, st->trimEndText.value(), st::boxLabel),
			st::boxRowPadding);
		const auto trimEndSlider = audioPanel->add(
			object_ptr<::Ui::MediaSlider>(audioPanel, st::autoDownloadLimitSlider),
			st::boxRowPadding);
		trimEndSlider->resize(st::autoDownloadLimitSlider.seekSize);
		trimEndSlider->setAlwaysDisplayMarker(true);
		trimEndSlider->setValue(1.0);
		trimEndSlider->setChangeProgressCallback([=](float64 v) {
			if (v >= 0.99 || st->audioDurationSec <= 0.0) {
				st->audioTrimEnd = 0.0;
				st->trimEndText = Spark::Tr(
					"Trim End: Full",
					"Конец: до конца",
					"Ende: Voll");
			} else {
				const double sec = v * st->audioDurationSec;
				st->audioTrimEnd = sec;
				st->trimEndText = Spark::Tr(
					"Trim End: %1",
					"Конец: %1",
					"Ende: %1").arg(FormatSecLabel(sec));
			}
		});

		const auto trimSilenceCheck = audioPanel->add(
			object_ptr<::Ui::Checkbox>(
				audioPanel,
				Spark::Tr(
					"⚡ Trim Silence (>350ms)",
					"⚡ Обрезать тишину (>350 мс)",
					"⚡ Stille kürzen (>350 ms)"),
				false,
				st::defaultCheckbox),
			st::boxRowPadding);
		trimSilenceCheck->checkedChanges() | rpl::on_next([=](bool checked) {
			st->trimSilence = checked;
		}, trimSilenceCheck->lifetime());

		audioPanel->add(
			object_ptr<::Ui::FlatLabel>(audioPanel, st->pitchText.value(), st::boxLabel),
			st::boxRowPadding);
		const auto pitchSlider = audioPanel->add(
			object_ptr<::Ui::MediaSlider>(audioPanel, st::autoDownloadLimitSlider),
			st::boxRowPadding);
		pitchSlider->resize(st::autoDownloadLimitSlider.seekSize);
		pitchSlider->setPseudoDiscrete(
			13,
			[](int idx) { return idx - 6; },
			0,
			[=](int semi) {
				st->pitchSemitones = semi;
				const QString sign = (semi > 0) ? u"+"_q : QString();
				st->pitchText = Spark::Tr(
					"Pitch: %1%2 st",
					"Тон: %1%2 пт",
					"Tonhöhe: %1%2 HT").arg(sign).arg(semi);
			});

		// --- Video Round Circle Panel ---
		const auto videoPanel = videoWrap->entity();
		::Ui::AddSkip(videoPanel);
		::Ui::AddSubsectionTitle(
			videoPanel,
			Spark::TrValue(
				"Round Video Circle Studio",
				"Студия видеокружков",
				"Videokreis-Studio"));

		const auto previewWidget = videoPanel->add(
			object_ptr<CirclePreviewWidget>(videoPanel),
			st::boxRowPadding);

		const auto updateVideoPreview = [=](const QString &path, double atSec) {
			if (path.isEmpty()) {
				return;
			}
			const int gen = ++st->previewGeneration;
			crl::async([weakBox = base::make_weak(box.get()), previewWidget, st, path, atSec, gen] {
				QImage img = extractVideoPreviewFrame(path, atSec);
				crl::on_main(weakBox, [=] {
					if (!weakBox || st->previewGeneration != gen || st->videoPath != path) {
						return;
					}
					previewWidget->setImage(img);
				});
			});
		};

		::Settings::AddButtonWithIcon(
			videoPanel,
			Spark::TrValue(
				"Choose Video File...",
				"Выбрать видеофайл...",
				"Videodatei auswählen..."),
			st::settingsButton,
			{ &st::menuIconVideoChat }
		)->setClickedCallback([=] {
			if (st->busy) {
				return;
			}
			const auto filter = Spark::Tr(
				"Video Files (*.mp4 *.mov *.mkv *.webm *.avi);;",
				"Видеофайлы (*.mp4 *.mov *.mkv *.webm *.avi);;",
				"Videodateien (*.mp4 *.mov *.mkv *.webm *.avi);;")
				+ ::FileDialog::AllFilesFilter();
			::FileDialog::GetOpenPath(
				QPointer<QWidget>(box.get()),
				Spark::Tr(
					"Select Video File",
					"Выберите видеофайл",
					"Videodatei auswählen"),
				filter,
				[weakBox = base::make_weak(box.get()), st, updateVideoPreview](
						::FileDialog::OpenResult &&res) {
					if (res.paths.isEmpty() || res.paths.front().isEmpty()) {
						return;
					}
					const auto path = res.paths.front();
					st->videoPath = path;
					st->videoStartOffset = 0.0;
					st->videoFileText = QFileInfo(path).fileName();
					st->statusText = Spark::Tr(
						"Loading preview...",
						"Загрузка превью...",
						"Vorschau wird geladen...");
					updateVideoPreview(path, 0.0);
					crl::async([weakBox, st, path] {
						const double dur = ProbeMediaDurationSec(path);
						crl::on_main(weakBox, [=] {
							if (!weakBox || st->videoPath != path) {
								return;
							}
							st->videoDurationSec = dur;
							st->videoFileText = (dur > 0.0)
								? (QFileInfo(path).fileName() + u" ("_q + FormatSecLabel(dur) + u")"_q)
								: QFileInfo(path).fileName();
							st->statusText = QString();
						});
					});
				});
		});

		videoPanel->add(
			object_ptr<::Ui::FlatLabel>(videoPanel, st->videoFileText.value(), st::boxDividerLabel),
			st::boxRowPadding);

		videoPanel->add(
			object_ptr<::Ui::FlatLabel>(videoPanel, st->videoOffsetText.value(), st::boxLabel),
			st::boxRowPadding);
		const auto videoOffsetSlider = videoPanel->add(
			object_ptr<::Ui::MediaSlider>(videoPanel, st::autoDownloadLimitSlider),
			st::boxRowPadding);
		videoOffsetSlider->resize(st::autoDownloadLimitSlider.seekSize);
		videoOffsetSlider->setAlwaysDisplayMarker(true);
		videoOffsetSlider->setValue(0.0);
		videoOffsetSlider->setChangeProgressCallback([=](float64 v) {
			const double sec = (st->videoDurationSec > 0.0) ? (v * st->videoDurationSec) : 0.0;
			st->videoStartOffset = sec;
			st->videoOffsetText = Spark::Tr(
				"Start Offset: %1",
				"Смещение начала: %1",
				"Startversatz: %1").arg(FormatSecLabel(sec));
		});
		videoOffsetSlider->setChangeFinishedCallback([=](float64 v) {
			const double sec = (st->videoDurationSec > 0.0) ? (v * st->videoDurationSec) : 0.0;
			st->videoStartOffset = sec;
			updateVideoPreview(st->videoPath, sec);
		});

		videoPanel->add(
			object_ptr<::Ui::FlatLabel>(videoPanel, st->videoDurationText.value(), st::boxLabel),
			st::boxRowPadding);
		const auto videoMaxDurSlider = videoPanel->add(
			object_ptr<::Ui::MediaSlider>(videoPanel, st::autoDownloadLimitSlider),
			st::boxRowPadding);
		videoMaxDurSlider->resize(st::autoDownloadLimitSlider.seekSize);
		videoMaxDurSlider->setPseudoDiscrete(
			55,
			[](int idx) { return idx + 5; },
			59,
			[=](int sec) {
				st->videoMaxDurationSec = sec;
				st->videoDurationText = Spark::Tr(
					"Max Duration: %1s",
					"Макс. длительность: %1 с",
					"Max. Dauer: %1s").arg(sec);
			});

		const auto muteAudioCheck = videoPanel->add(
			object_ptr<::Ui::Checkbox>(
				videoPanel,
				Spark::Tr(
					"Mute Audio",
					"Без звука",
					"Ton stummschalten"),
				false,
				st::defaultCheckbox),
			st::boxRowPadding);
		muteAudioCheck->checkedChanges() | rpl::on_next([=](bool checked) {
			st->muteAudio = checked;
		}, muteAudioCheck->lifetime());

		box->addRow(
			object_ptr<::Ui::FlatLabel>(box, st->statusText.value(), st::boxDividerLabel),
			st::boxRowPadding);

		const auto sendBtn = box->addRow(
			object_ptr<::Ui::RoundButton>(
				box,
				Spark::TrValue(
					"Send as Voice Note",
					"Отправить голосовым",
					"Als Sprachnachricht senden"),
				st::defaultActiveButton),
			st::boxRowPadding);
		sendBtn->setFullWidth(st::boxWideWidth - st::boxRowPadding.left() - st::boxRowPadding.right());

		modeTabs->sectionActivated() | rpl::on_next([=](int section) {
			if (st->busy) {
				modeTabs->setActiveSectionFast(st->isVideoMode ? 1 : 0);
				return;
			}
			st->isVideoMode = (section == 1);
			audioWrap->toggle(!st->isVideoMode, anim::type::normal);
			videoWrap->toggle(st->isVideoMode, anim::type::normal);
			sendBtn->setText(st->isVideoMode
				? Spark::TrValue(
					"Send as Round Video Circle",
					"Отправить видеокружком",
					"Als Videokreis senden")
				: Spark::TrValue(
					"Send as Voice Note",
					"Отправить голосовым",
					"Als Sprachnachricht senden"));
		}, modeTabs->lifetime());

		sendBtn->setClickedCallback([=] {
			if (st->busy) {
				return;
			}
			const auto weakBox = base::make_weak(box.get());
			if (!st->isVideoMode) {
				if (st->audioPath.isEmpty()) {
					box->showToast(Spark::Tr(
						"Please choose an audio file first.",
						"Сначала выберите аудиофайл.",
						"Bitte wähle zuerst eine Audiodatei."));
					return;
				}
				st->busy = true;
				box->showLoading(true);
				st->statusText = Spark::Tr(
					"Transcoding audio to Opus voice note...",
					"Конвертация аудио в голосовое сообщение...",
					"Audio wird in Opus-Sprachnachricht konvertiert...");
				const auto path = st->audioPath;
				const VoiceTranscodeOptions opts{
					.trimStartSec = st->audioTrimStart,
					.trimEndSec = st->audioTrimEnd,
					.trimSilence = st->trimSilence,
					.pitchSemitones = st->pitchSemitones,
				};
				crl::async([weakBox, weakCtrl, weakSession, st, path, opts, targetPeerId, topicRootMsgId] {
					auto result = transcodeAudioFileToVoice(path, opts);
					crl::on_main(weakSession, [weakBox, weakCtrl, st, targetPeerId, topicRootMsgId, result = std::move(result)]() mutable {
						st->busy = false;
						if (weakBox) {
							weakBox->showLoading(false);
						}
						const auto ctrl = weakCtrl.get();
						if (!result.ok) {
							const QString msg = result.error.isEmpty()
								? Spark::Tr(
									"Audio transcoding failed.",
									"Ошибка конвертации аудио.",
									"Audiokonvertierung fehlgeschlagen.")
								: result.error;
							st->statusText = msg;
							if (weakBox) {
								weakBox->showToast(msg);
							} else if (ctrl) {
								ctrl->showToast(msg);
							}
							return;
						}
						if (ctrl) {
							SendVoiceOrCircleMessage(
								ctrl,
								targetPeerId,
								topicRootMsgId,
								result.oggOpusBytes,
								result.waveform,
								result.durationMs,
								false);
							ctrl->showToast(Spark::Tr(
								"Voice note sent!",
								"Голосовое сообщение отправлено!",
								"Sprachnachricht gesendet!"));
						}
						if (weakBox) {
							weakBox->closeBox();
						}
					});
				});
			} else {
				if (st->videoPath.isEmpty()) {
					box->showToast(Spark::Tr(
						"Please choose a video file first.",
						"Сначала выберите видеофайл.",
						"Bitte wähle zuerst eine Videodatei."));
					return;
				}
				st->busy = true;
				box->showLoading(true);
				st->statusText = Spark::Tr(
					"Encoding 400x400 round video circle...",
					"Кодирование видеокружка 400x400...",
					"400x400-Videokreis wird kodiert...");
				const auto path = st->videoPath;
				const RoundVideoTranscodeOptions opts{
					.trimStartSec = st->videoStartOffset,
					.maxDurationSec = double(st->videoMaxDurationSec),
					.squareSize = kDefaultSquareSize,
					.muteAudio = st->muteAudio,
				};
				crl::async([weakBox, weakCtrl, weakSession, st, path, opts, targetPeerId, topicRootMsgId] {
					auto result = transcodeVideoFileToRoundCircle(path, opts);
					crl::on_main(weakSession, [weakBox, weakCtrl, st, targetPeerId, topicRootMsgId, result = std::move(result)]() mutable {
						st->busy = false;
						if (weakBox) {
							weakBox->showLoading(false);
						}
						const auto ctrl = weakCtrl.get();
						if (!result.ok) {
							const QString msg = result.error.isEmpty()
								? Spark::Tr(
									"Video encoding failed.",
									"Ошибка кодирования видео.",
									"Videokodierung fehlgeschlagen.")
								: result.error;
							st->statusText = msg;
							if (weakBox) {
								weakBox->showToast(msg);
							} else if (ctrl) {
								ctrl->showToast(msg);
							}
							return;
						}
						if (ctrl) {
							SendVoiceOrCircleMessage(
								ctrl,
								targetPeerId,
								topicRootMsgId,
								result.mp4Bytes,
								result.waveform,
								result.durationMs,
								true);
							ctrl->showToast(Spark::Tr(
								"Round video circle sent!",
								"Видеокружок отправлен!",
								"Videokreis gesendet!"));
						}
						if (weakBox) {
							weakBox->closeBox();
						}
					});
				});
			}
		});

		box->addButton(
			Spark::TrValue("Close", "Закрыть", "Schließen"),
			[=] { box->closeBox(); });
	});

	controller->show(std::move(box), ::Ui::LayerOption::KeepOther);
}

void ShowSystemAudioRecorderBox(
		Window::SessionController *controller,
		PeerData *targetPeer,
		qint64 topicRootMsgId) {
	if (!controller) {
		return;
	}
	const auto weakCtrl = base::make_weak(controller);
	const auto weakSession = base::make_weak(&controller->session());
	const ::PeerId targetPeerId = targetPeer
		? targetPeer->id
		: controller->session().user()->id;

	auto box = Box([=](not_null<::Ui::GenericBox*> box) {
		box->setWidth(st::boxWideWidth);
		box->setTitle(Spark::TrValue(
			"System Audio Recorder",
			"Запись системного звука",
			"Systemaudio-Rekorder"));

#ifndef Q_OS_WIN
		box->addRow(
			object_ptr<::Ui::FlatLabel>(
				box,
				Spark::TrValue(
					"WASAPI Loopback PC audio capture is available on Windows.",
					"Захват системного звука WASAPI Loopback доступен только в Windows.",
					"WASAPI-Loopback-Systemaudioaufnahme ist unter Windows verfügbar."),
				st::boxLabel),
			st::boxRowPadding);
		box->addButton(
			Spark::TrValue("Close", "Закрыть", "Schließen"),
			[=] { box->closeBox(); });
#else
		const auto state = std::make_shared<LoopbackRecorderState>();
		struct UiState {
			bool trimSilence = false;
			bool encoding = false;
			rpl::variable<QString> timerText;
			rpl::variable<QString> statusText;
		};
		const auto uiState = std::make_shared<UiState>();
		uiState->timerText = u"00:00"_q;
		uiState->statusText = Spark::Tr(
			"Ready to record desktop audio output (max 10:00).",
			"Готов к записи звука рабочего стола (макс. 10:00).",
			"Bereit zur Aufnahme der Desktop-Audioausgabe (max. 10:00).");

		const auto layout = box->verticalLayout();
		::Ui::AddSubsectionTitle(
			layout,
			Spark::TrValue(
				"WASAPI Loopback Capture",
				"Захват WASAPI Loopback",
				"WASAPI-Loopback-Aufnahme"));

		box->addRow(
			object_ptr<::Ui::FlatLabel>(box, uiState->timerText.value(), st::boxLabel),
			st::boxRowPadding);

		const auto vuBar = box->addRow(
			object_ptr<PeakVuBarWidget>(box),
			st::boxRowPadding);

		const auto trimSilenceCheck = box->addRow(
			object_ptr<::Ui::Checkbox>(
				box,
				Spark::Tr(
					"⚡ Trim Silence",
					"⚡ Обрезать тишину",
					"⚡ Stille kürzen"),
				false,
				st::defaultCheckbox),
			st::boxRowPadding);
		trimSilenceCheck->checkedChanges() | rpl::on_next([=](bool checked) {
			uiState->trimSilence = checked;
		}, trimSilenceCheck->lifetime());

		box->addRow(
			object_ptr<::Ui::FlatLabel>(box, uiState->statusText.value(), st::boxDividerLabel),
			st::boxRowPadding);

		const auto actionBtn = box->addRow(
			object_ptr<::Ui::RoundButton>(
				box,
				Spark::TrValue(
					"Start Recording",
					"Начать запись",
					"Aufnahme starten"),
				st::defaultActiveButton),
			st::boxRowPadding);
		actionBtn->setFullWidth(
			st::boxWideWidth - st::boxRowPadding.left() - st::boxRowPadding.right());

		const auto pollTimer = box->lifetime().make_state<base::Timer>();

		const auto stopAndSend = [=] {
			if (!state->recording.load(std::memory_order_acquire) || uiState->encoding) {
				return;
			}
			pollTimer->cancel();
			state->stopFlag.store(true, std::memory_order_release);
			if (state->worker.joinable()) {
				state->worker.join();
			}
			state->recording.store(false, std::memory_order_release);
			vuBar->setLevel(0.0f);

			std::vector<float> capturedPcm;
			int srcSampleRate = state->sampleRate.load(std::memory_order_acquire);
			QString captureError;
			{
				std::lock_guard<std::mutex> lock(state->mutex);
				capturedPcm = std::move(state->pcm);
				captureError = state->error;
			}
			if (!captureError.isEmpty() && capturedPcm.empty()) {
				uiState->statusText = captureError;
				actionBtn->setText(Spark::TrValue(
					"Start Recording",
					"Начать запись",
					"Aufnahme starten"));
				box->showToast(captureError);
				return;
			}
			if (capturedPcm.empty()) {
				const QString msg = Spark::Tr(
					"No audio samples were captured.",
					"Аудиосэмплы не записаны.",
					"Es wurden keine Audiosamples aufgenommen.");
				uiState->statusText = msg;
				actionBtn->setText(Spark::TrValue(
					"Start Recording",
					"Начать запись",
					"Aufnahme starten"));
				box->showToast(msg);
				return;
			}

			uiState->encoding = true;
			box->showLoading(true);
			uiState->statusText = Spark::Tr(
				"Encoding Opus voice note...",
				"Кодирование голосового сообщения Opus...",
				"Opus-Sprachnachricht wird kodiert...");

			const bool trimSilence = uiState->trimSilence;
			const auto weakBox = base::make_weak(box.get());
			crl::async([weakBox, weakCtrl, weakSession, uiState, targetPeerId, topicRootMsgId, trimSilence, srcSampleRate, pcm = std::move(capturedPcm)]() mutable {
				auto resampled = (srcSampleRate != kVoiceSampleRate)
					? ResampleMonoFloat(pcm, srcSampleRate, kVoiceSampleRate)
					: std::move(pcm);
				auto result = ProcessPcmAndEncodeVoice(
					std::move(resampled),
					VoiceTranscodeOptions{ .trimSilence = trimSilence });
				crl::on_main(weakSession, [weakBox, weakCtrl, uiState, targetPeerId, topicRootMsgId, result = std::move(result)]() mutable {
					uiState->encoding = false;
					if (weakBox) {
						weakBox->showLoading(false);
					}
					const auto ctrl = weakCtrl.get();
					if (!result.ok) {
						const QString msg = result.error.isEmpty()
							? Spark::Tr(
								"Voice encoding failed.",
								"Ошибка кодирования голосового сообщения.",
								"Sprachkodierung fehlgeschlagen.")
							: result.error;
						uiState->statusText = msg;
						if (weakBox) {
							weakBox->showToast(msg);
						} else if (ctrl) {
							ctrl->showToast(msg);
						}
						return;
					}
					if (ctrl) {
						SendVoiceOrCircleMessage(
							ctrl,
							targetPeerId,
							topicRootMsgId,
							result.oggOpusBytes,
							result.waveform,
							result.durationMs,
							false);
						ctrl->showToast(Spark::Tr(
							"System audio voice note sent!",
							"Голосовое из системного звука отправлено!",
							"Systemaudio-Sprachnachricht gesendet!"));
					}
					if (weakBox) {
						weakBox->closeBox();
					}
				});
			});
		};

		pollTimer->setCallback([=] {
			if (!state->recording.load(std::memory_order_acquire)) {
				return;
			}
			const int sr = std::max(1, state->sampleRate.load(std::memory_order_acquire));
			const int64_t samples = state->recordedSamples.load(std::memory_order_acquire);
			const int secs = int(samples / int64_t(sr));
			uiState->timerText = FormatMmSs(secs);
			vuBar->setLevel(state->peakLevel.load(std::memory_order_acquire));

			if (state->maxReached.load(std::memory_order_acquire)) {
				stopAndSend();
				return;
			}
			QString err;
			{
				std::lock_guard<std::mutex> lock(state->mutex);
				err = state->error;
			}
			if (!err.isEmpty()) {
				stopAndSend();
			}
		});

		actionBtn->setClickedCallback([=] {
			if (uiState->encoding) {
				return;
			}
			if (state->recording.load(std::memory_order_acquire)) {
				stopAndSend();
				return;
			}
			if (state->worker.joinable()) {
				state->stopFlag.store(true, std::memory_order_release);
				state->worker.join();
			}
			{
				std::lock_guard<std::mutex> lock(state->mutex);
				state->pcm.clear();
				state->error.clear();
			}
			state->stopFlag.store(false, std::memory_order_release);
			state->maxReached.store(false, std::memory_order_release);
			state->peakLevel.store(0.0f, std::memory_order_release);
			state->recordedSamples.store(0, std::memory_order_release);
			state->recording.store(true, std::memory_order_release);

			uiState->timerText = u"00:00"_q;
			uiState->statusText = Spark::Tr(
				"Recording PC audio output...",
				"Идёт запись звука с ПК...",
				"PC-Audioausgabe wird aufgenommen...");
			actionBtn->setText(Spark::TrValue(
				"Stop & Send Voice Note",
				"Остановить и отправить",
				"Stoppen & Sprachnachricht senden"));

			LoopbackRecorderState *rawState = state.get();
			state->worker = std::thread([rawState] {
				const HRESULT coHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
				const bool coInited = (coHr == S_OK || coHr == S_FALSE);
				const auto coGuard = gsl::finally([&] {
					if (coInited) {
						CoUninitialize();
					}
				});

				const auto setErr = [&](const QString &msg) {
					std::lock_guard<std::mutex> lock(rawState->mutex);
					rawState->error = msg;
				};

				Microsoft::WRL::ComPtr<IMMDeviceEnumerator> enumerator;
				if (FAILED(CoCreateInstance(
						__uuidof(MMDeviceEnumerator),
						nullptr,
						CLSCTX_ALL,
						IID_PPV_ARGS(&enumerator))) || !enumerator) {
					setErr(Spark::Tr(
						"Failed to create WASAPI device enumerator.",
						"Не удалось создать перечислитель устройств WASAPI.",
						"WASAPI-Geräteenumerator konnte nicht erstellt werden."));
					return;
				}

				Microsoft::WRL::ComPtr<IMMDevice> device;
				if (FAILED(enumerator->GetDefaultAudioEndpoint(
						eRender,
						eConsole,
						&device)) || !device) {
					setErr(Spark::Tr(
						"No default audio output endpoint found.",
						"Устройство вывода звука по умолчанию не найдено.",
						"Kein Standard-Audioausgabegerät gefunden."));
					return;
				}

				Microsoft::WRL::ComPtr<IAudioClient> audioClient;
				if (FAILED(device->Activate(
						__uuidof(IAudioClient),
						CLSCTX_ALL,
						nullptr,
						reinterpret_cast<void**>(audioClient.GetAddressOf())))
					|| !audioClient) {
					setErr(Spark::Tr(
						"Failed to activate WASAPI audio client.",
						"Не удалось активировать аудиоклиент WASAPI.",
						"WASAPI-Audioclient konnte nicht aktiviert werden."));
					return;
				}

				WAVEFORMATEX *pwfx = nullptr;
				if (FAILED(audioClient->GetMixFormat(&pwfx)) || !pwfx) {
					setErr(Spark::Tr(
						"Failed to query WASAPI mix format.",
						"Не удалось получить формат микшера WASAPI.",
						"WASAPI-Mixformat konnte nicht abgefragt werden."));
					return;
				}
				const auto wfxGuard = gsl::finally([&] {
					CoTaskMemFree(pwfx);
				});

				const int sr = std::max(8000, int(pwfx->nSamplesPerSec));
				const int channels = std::max(1, int(pwfx->nChannels));
				const int bitsPerSample = int(pwfx->wBitsPerSample);
				const bool isFloat = IsFloatWaveFormat(pwfx);
				rawState->sampleRate.store(sr, std::memory_order_release);

				if (FAILED(audioClient->Initialize(
						AUDCLNT_SHAREMODE_SHARED,
						AUDCLNT_STREAMFLAGS_LOOPBACK,
						10000000,
						0,
						pwfx,
						nullptr))) {
					setErr(Spark::Tr(
						"Failed to initialize WASAPI loopback stream.",
						"Не удалось инициализировать поток WASAPI Loopback.",
						"WASAPI-Loopback-Stream konnte nicht initialisiert werden."));
					return;
				}

				Microsoft::WRL::ComPtr<IAudioCaptureClient> captureClient;
				if (FAILED(audioClient->GetService(IID_PPV_ARGS(&captureClient)))
					|| !captureClient) {
					setErr(Spark::Tr(
						"Failed to acquire WASAPI capture client.",
						"Не удалось получить клиент захвата WASAPI.",
						"WASAPI-Capture-Client konnte nicht abgerufen werden."));
					return;
				}

				if (FAILED(audioClient->Start())) {
					setErr(Spark::Tr(
						"Failed to start WASAPI loopback capture.",
						"Не удалось запустить захват WASAPI Loopback.",
						"WASAPI-Loopback-Aufnahme konnte nicht gestartet werden."));
					return;
				}
				const auto stopClientGuard = gsl::finally([&] {
					audioClient->Stop();
				});

				const int64_t maxSamples = int64_t(sr) * int64_t(kMaxLoopbackSeconds);
				const auto startTime = std::chrono::steady_clock::now();
				auto lastPacketTime = startTime;
				int64_t totalEmitted = 0;

				while (!rawState->stopFlag.load(std::memory_order_acquire)) {
					if (totalEmitted >= maxSamples) {
						rawState->maxReached.store(true, std::memory_order_release);
						break;
					}

					UINT32 packetLength = 0;
					HRESULT hr = captureClient->GetNextPacketSize(&packetLength);
					if (FAILED(hr)) {
						setErr(Spark::Tr(
							"WASAPI audio device interrupted.",
							"Аудиоустройство WASAPI было прервано.",
							"WASAPI-Audiogerät wurde unterbrochen."));
						break;
					}

					if (packetLength == 0) {
						std::this_thread::sleep_for(std::chrono::milliseconds(10));
						const auto now = std::chrono::steady_clock::now();
						const auto silenceMs = std::chrono::duration_cast<
							std::chrono::milliseconds>(now - lastPacketTime).count();
						if (silenceMs >= 20) {
							const auto elapsedUs = std::chrono::duration_cast<
								std::chrono::microseconds>(now - startTime).count();
							const int64_t expectedTotal = (elapsedUs * int64_t(sr)) / 1'000'000LL;
							const int64_t deficit = std::min<int64_t>(
								maxSamples - totalEmitted,
								std::max<int64_t>(int64_t(sr / 50), expectedTotal - totalEmitted));
							if (deficit > 0) {
								const size_t chunkCount = size_t(std::min<int64_t>(
									deficit,
									int64_t(sr / 10)));
								{
									std::lock_guard<std::mutex> lock(rawState->mutex);
									rawState->pcm.insert(rawState->pcm.end(), chunkCount, 0.0f);
								}
								totalEmitted += int64_t(chunkCount);
								rawState->recordedSamples.store(
									totalEmitted,
									std::memory_order_release);
							}
							rawState->peakLevel.store(0.0f, std::memory_order_release);
							lastPacketTime = now;
						}
						continue;
					}

					std::vector<float> localChunk;
					float maxChunkPeak = 0.0f;
					while (packetLength > 0
						&& !rawState->stopFlag.load(std::memory_order_acquire)) {
						BYTE *pData = nullptr;
						UINT32 numFrames = 0;
						DWORD flags = 0;
						hr = captureClient->GetBuffer(
							&pData,
							&numFrames,
							&flags,
							nullptr,
							nullptr);
						if (FAILED(hr)) {
							break;
						}
						if (numFrames > 0) {
							if ((flags & AUDCLNT_BUFFERFLAGS_SILENT) || !pData) {
								localChunk.insert(localChunk.end(), size_t(numFrames), 0.0f);
							} else {
								float pktPeak = 0.0f;
								AppendWasapiFramesAsMonoFloat(
									pData,
									numFrames,
									channels,
									bitsPerSample,
									isFloat,
									localChunk,
									pktPeak);
								maxChunkPeak = std::max(maxChunkPeak, pktPeak);
							}
						}
						captureClient->ReleaseBuffer(numFrames);
						if (FAILED(captureClient->GetNextPacketSize(&packetLength))) {
							break;
						}
					}

					if (!localChunk.empty()) {
						const int64_t room = maxSamples - totalEmitted;
						if (room <= 0) {
							rawState->maxReached.store(true, std::memory_order_release);
							break;
						}
						if (int64_t(localChunk.size()) > room) {
							localChunk.resize(size_t(room));
						}
						{
							std::lock_guard<std::mutex> lock(rawState->mutex);
							rawState->pcm.insert(
								rawState->pcm.end(),
								localChunk.begin(),
								localChunk.end());
						}
						totalEmitted += int64_t(localChunk.size());
						rawState->recordedSamples.store(
							totalEmitted,
							std::memory_order_release);
						rawState->peakLevel.store(maxChunkPeak, std::memory_order_release);
						lastPacketTime = std::chrono::steady_clock::now();
					}
				}
			});

			pollTimer->callEach(60);
		});

		box->boxClosing() | rpl::on_next([=] {
			pollTimer->cancel();
			state->stopFlag.store(true, std::memory_order_release);
			state->recording.store(false, std::memory_order_release);
			if (state->worker.joinable()) {
				state->worker.join();
			}
		}, box->lifetime());

		box->addButton(
			Spark::TrValue("Close", "Закрыть", "Schließen"),
			[=] { box->closeBox(); });
#endif // Q_OS_WIN
	});

	controller->show(std::move(box), ::Ui::LayerOption::KeepOther);
}

void SendFileAsVoiceOrCircleAsync(
		Main::Session *session,
		PeerData *targetPeer,
		const FullReplyTo &replyTo,
		const Api::SendOptions &options,
		const QString &filePath,
		bool asRoundVideo,
		std::shared_ptr<ChatHelpers::Show> show) {
	if (!session || !targetPeer || filePath.isEmpty()) {
		return;
	}
	if (show) {
		show->showToast(asRoundVideo
			? Spark::Tr(
				"Encoding round video circle...",
				"Кодирование видеокружка...",
				"Videokreis wird kodiert...")
			: Spark::Tr(
				"Converting audio to voice note...",
				"Конвертация аудио в голосовое...",
				"Audio wird in Sprachnachricht konvertiert..."));
	}
	const auto weakSession = base::make_weak(session);
	const auto peerId = targetPeer->id;
	const auto trimSilence = Spark::NextGen::autoTrimVoiceSilence();
	const auto pitch = Spark::NextGen::voicePitchSemitones();
	crl::async([weakSession, peerId, replyTo, options, filePath, asRoundVideo, show, trimSilence, pitch] {
		QByteArray bytes;
		QVector<uchar> waveform;
		int durationMs = 0;
		bool ok = false;
		QString err;
		if (asRoundVideo) {
			RoundVideoTranscodeOptions ropts;
			ropts.maxDurationSec = 59.0;
			ropts.squareSize = kDefaultSquareSize;
			auto res = transcodeVideoFileToRoundCircle(filePath, ropts);
			ok = res.ok;
			bytes = std::move(res.mp4Bytes);
			waveform = std::move(res.waveform);
			durationMs = res.durationMs;
			err = std::move(res.error);
		} else {
			VoiceTranscodeOptions vopts;
			vopts.trimSilence = trimSilence;
			vopts.pitchSemitones = pitch;
			auto res = transcodeAudioFileToVoice(filePath, vopts);
			ok = res.ok;
			bytes = std::move(res.oggOpusBytes);
			waveform = std::move(res.waveform);
			durationMs = res.durationMs;
			err = std::move(res.error);
		}
		crl::on_main(weakSession, [weakSession, peerId, replyTo, options, asRoundVideo, show, ok, err, bytes = std::move(bytes), waveform = std::move(waveform), durationMs]() mutable {
			const auto strong = weakSession.get();
			if (!strong) {
				return;
			}
			if (!ok || bytes.isEmpty()) {
				if (show) {
					show->showToast(err.isEmpty()
						? Spark::Tr("Conversion failed.", "Ошибка конвертации.", "Konvertierung fehlgeschlagen.")
						: err);
				}
				return;
			}
			const auto peer = strong->data().peerLoaded(peerId);
			if (!peer || !::Data::CanSendAnything(peer)) {
				return;
			}
			auto action = Api::SendAction(strong->data().history(peer));
			action.clearDraft = false;
			action.replyTo = replyTo;
			action.options = options;
			strong->api().sendVoiceMessage(
				bytes,
				ToTdWaveform(waveform),
				crl::time(std::max(1, durationMs)),
				asRoundVideo,
				action);
			if (show) {
				show->showToast(asRoundVideo
					? Spark::Tr("Round video circle sent!", "Видеокружок отправлен!", "Videokreis gesendet!")
					: Spark::Tr("Voice note sent!", "Голосовое отправлено!", "Sprachnachricht gesendet!"));
			}
		});
	});
}

#endif // SPARK_DESKTOP_BUILD

} // namespace Spark::MediaStudio
