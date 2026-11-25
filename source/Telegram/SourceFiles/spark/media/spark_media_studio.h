#pragma once

#include <QByteArray>
#include <QImage>
#include <QString>
#include <QVector>

class QWidget;

#if defined(SPARK_DESKTOP_BUILD)
#include <memory>
class PeerData;
struct FullReplyTo;
namespace Api {
struct SendOptions;
} // namespace Api
namespace ChatHelpers {
class Show;
} // namespace ChatHelpers
namespace Main {
class Session;
} // namespace Main
namespace Window {
class SessionController;
} // namespace Window
#endif

namespace Spark::MediaStudio {

struct VoiceTranscodeOptions {
	double trimStartSec = 0.0;
	double trimEndSec = 0.0; // <= 0 means full length
	bool trimSilence = false;
	int pitchSemitones = 0; // -6 .. +6
};

struct VoiceTranscodeResult {
	bool ok = false;
	QByteArray oggOpusBytes;
	QVector<uchar> waveform;
	int durationMs = 0;
	QString error;
};

struct RoundVideoTranscodeOptions {
	double trimStartSec = 0.0;
	double maxDurationSec = 59.0;
	int squareSize = 400;
	bool muteAudio = false;
	double cropZoom = 1.0;    // 1.0 .. 3.0
	double cropOffsetX = 0.0; // -1.0 .. +1.0
	double cropOffsetY = 0.0; // -1.0 .. +1.0
};

struct RoundVideoTranscodeResult {
	bool ok = false;
	QByteArray mp4Bytes;
	QVector<uchar> waveform;
	int durationMs = 0;
	QImage previewFrame;
	QString error;
};

// #12 & #14 Transcode arbitrary audio file (.mp3/.wav/.flac/.m4a/.ogg) or raw PCM/Ogg bytes
// into 48kHz mono libopus Ogg with genuine 5-bit-ready 100-sample waveform.
[[nodiscard]] VoiceTranscodeResult transcodeAudioFileToVoice(
	const QString &filePath,
	const VoiceTranscodeOptions &options = {});

[[nodiscard]] VoiceTranscodeResult postProcessVoiceBytes(
	const QByteArray &oggBytes,
	bool trimSilence,
	int pitchSemitones);

// #12 Transcode & center-crop arbitrary video (.mp4/.mov/.mkv/.webm) into a 400x400
// YUV420P H.264 + AAC MP4 ready for ApiWrap::sendVoiceMessage(..., video=true, ...).
[[nodiscard]] RoundVideoTranscodeResult transcodeVideoFileToRoundCircle(
	const QString &filePath,
	const RoundVideoTranscodeOptions &options = {});

[[nodiscard]] QImage extractVideoPreviewFrame(
	const QString &filePath,
	double atSeconds = 0.0,
	double cropZoom = 1.0,
	double cropOffsetX = 0.0,
	double cropOffsetY = 0.0);

#if defined(SPARK_DESKTOP_BUILD)
// #12 Native Voice & Round Video Circle Studio dialog
void ShowMediaCircleVoiceStudioBox(
	Window::SessionController *controller,
	PeerData *targetPeer,
	qint64 topicRootMsgId = 0);

// Pre-loaded entry point for SendFilesBox / right-click integration
void ShowMediaCircleVoiceStudioBoxForFile(
	Window::SessionController *controller,
	PeerData *targetPeer,
	const QString &initialFilePath,
	bool startAsRoundVideo,
	qint64 topicRootMsgId = 0);

// #13 Windows WASAPI Loopback PC System Audio -> Voice Note recorder dialog
void ShowSystemAudioRecorderBox(
	Window::SessionController *controller,
	PeerData *targetPeer,
	qint64 topicRootMsgId = 0);

// Async transcode & send helper for SendFilesBox "Send as Voice Note / Video Circle"
void SendFileAsVoiceOrCircleAsync(
	Main::Session *session,
	PeerData *targetPeer,
	const FullReplyTo &replyTo,
	const Api::SendOptions &options,
	const QString &filePath,
	bool asRoundVideo,
	std::shared_ptr<ChatHelpers::Show> show);
#endif

} // namespace Spark::MediaStudio
