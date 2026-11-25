// Spark Desktop - Offline Windows Image OCR (#7), Morning Briefing Unread Digest (#9),
// and Built-in AI Model Hub & Benchmark (#11).
#include "spark/ui/spark_nextgen_ui.h"

#include "spark/ai/spark_embedding_engine.h"
#include "spark/ai/spark_llama_engine.h"
#include "spark/ai/spark_whisper_engine.h"
#include "spark/spark_i18n.h"
#include "spark/spark_settings.h"
#include "spark/spark_types.h"

#ifdef Q_OS_WIN
#include "platform/platform_text_recognition.h"
#include "base/platform/win/base_windows_winrt.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <dxgi.h>

#pragma warning(push)
#pragma warning(disable:4265)
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Globalization.h>
#include <winrt/Windows.Graphics.Imaging.h>
#include <winrt/Windows.Media.Ocr.h>
#include <winrt/Windows.Security.Cryptography.h>
#include <winrt/Windows.Storage.Streams.h>
#pragma warning(pop)

#ifdef small
#undef small
#endif
#ifdef hyper
#undef hyper
#endif
#ifdef interface
#undef interface
#endif
#ifdef min
#undef min
#endif
#ifdef max
#undef max
#endif
#ifdef GetCurrentTime
#undef GetCurrentTime
#endif
#endif // Q_OS_WIN

#include <QtCore/QCoreApplication>
#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QLocale>
#include <QtCore/QPointer>
#include <QtCore/QRegularExpression>
#include <QtCore/QSet>
#include <QtCore/QUrl>
#include <QtGui/QClipboard>
#include <QtGui/QGuiApplication>
#include <QtGui/QImage>
#include <QtNetwork/QNetworkAccessManager>
#include <QtNetwork/QNetworkReply>
#include <QtNetwork/QNetworkRequest>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <future>
#include <map>
#include <memory>
#include <utility>
#include <vector>

#if defined(SPARK_DESKTOP_BUILD)
#include "base/weak_ptr.h"
#include "boxes/abstract_box.h"
#include "core/application.h"
#include "data/data_folder.h"
#include "data/data_groups.h"
#include "data/data_peer.h"
#include "data/data_session.h"
#include "dialogs/dialogs_indexed_list.h"
#include "dialogs/dialogs_main_list.h"
#include "dialogs/dialogs_row.h"
#include "history/history.h"
#include "history/history_item.h"
#include "history/history_item_text.h"
#include "history/view/history_view_element.h"
#include "main/main_session.h"
#include "menu/menu_mark_as_read.h"
#include "settings/settings_common.h"
#include "spark/storage/spark_database.h"
#include "ui/layers/generic_box.h"
#include "ui/toast/toast.h"
#include "ui/vertical_list.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/widgets/labels.h"
#include "ui/wrap/slide_wrap.h"
#include "ui/wrap/vertical_layout.h"
#include "window/window_controller.h"
#include "window/window_session_controller.h"
#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "styles/style_settings.h"
#include "styles/style_widgets.h"

#include <QtWidgets/QTextEdit>

#include <crl/crl_async.h>
#include <crl/crl_on_main.h>
#include <rpl/rpl.h>
#endif // SPARK_DESKTOP_BUILD

#ifdef Q_OS_WIN
namespace Platform {
namespace TextRecognition {
namespace {

[[nodiscard]] winrt::Windows::Media::Ocr::OcrEngine CreateOcrEngine() {
	using winrt::Windows::Media::Ocr::OcrEngine;
	using winrt::Windows::Globalization::Language;

	if (auto engine = OcrEngine::TryCreateFromUserProfileLanguages()) {
		return engine;
	}
	const auto languages = OcrEngine::AvailableRecognizerLanguages();
	if (languages && languages.Size() > 0) {
		if (auto engine = OcrEngine::TryCreateFromLanguage(languages.GetAt(0))) {
			return engine;
		}
	}
	const Language enUs(L"en-US");
	if (OcrEngine::IsLanguageSupported(enUs)) {
		if (auto engine = OcrEngine::TryCreateFromLanguage(enUs)) {
			return engine;
		}
	}
	return nullptr;
}

[[nodiscard]] QRect RectFromWinRt(const winrt::Windows::Foundation::Rect &rect) {
	return QRect(
		qRound(rect.X),
		qRound(rect.Y),
		(std::max)(1, qRound(rect.Width)),
		(std::max)(1, qRound(rect.Height)));
}

[[nodiscard]] std::vector<QRect> BuildLineGlyphs(
		const QString &lineText,
		const QRect &lineRect,
		const std::vector<std::pair<QString, QRect>> &words) {
	if (lineText.isEmpty() || words.empty()) {
		return {};
	}
	std::vector<QRect> glyphs(static_cast<std::size_t>(lineText.size()));
	int cursor = 0;
	QRect prevWordRect;
	for (const auto &[wordText, wordRect] : words) {
		if (wordText.isEmpty()) {
			continue;
		}
		const int found = lineText.indexOf(wordText, cursor);
		if (found < 0) {
			return {};
		}
		for (int i = cursor; i < found; ++i) {
			const int left = prevWordRect.isNull()
				? wordRect.left()
				: prevWordRect.right();
			const int right = wordRect.left();
			const int width = (std::max)(1, right - left);
			glyphs[static_cast<std::size_t>(i)] = QRect(
				left,
				lineRect.top(),
				width,
				(std::max)(1, lineRect.height()));
		}
		const int wordLen = wordText.size();
		for (int j = 0; j < wordLen; ++j) {
			const int x0 = wordRect.left() + (wordRect.width() * j) / wordLen;
			const int x1 = wordRect.left()
				+ (wordRect.width() * (j + 1)) / wordLen;
			glyphs[static_cast<std::size_t>(found + j)] = QRect(
				x0,
				wordRect.top(),
				(std::max)(1, x1 - x0),
				(std::max)(1, wordRect.height()));
		}
		cursor = found + wordLen;
		prevWordRect = wordRect;
	}
	for (int i = cursor; i < lineText.size(); ++i) {
		const int left = prevWordRect.isNull()
			? lineRect.left()
			: prevWordRect.right();
		glyphs[static_cast<std::size_t>(i)] = QRect(
			left,
			lineRect.top(),
			1,
			(std::max)(1, lineRect.height()));
	}
	for (const auto &g : glyphs) {
		if (g.isNull()) {
			return {};
		}
	}
	return glyphs;
}

} // namespace

bool IsAvailable() {
	static const bool kAvailable = [] {
		const auto ok = base::WinRT::Try([&] {
			using winrt::Windows::Media::Ocr::OcrEngine;
			using winrt::Windows::Globalization::Language;
			if (OcrEngine::TryCreateFromUserProfileLanguages()) {
				return true;
			}
			const auto languages = OcrEngine::AvailableRecognizerLanguages();
			if (languages && languages.Size() > 0) {
				return true;
			}
			const Language enUs(L"en-US");
			return OcrEngine::IsLanguageSupported(enUs);
		});
		return ok.value_or(false);
	}();
	return kAvailable;
}

Result RecognizeText(const QImage &image) {
	auto result = Result();
	if (image.isNull() || image.width() <= 0 || image.height() <= 0) {
		return result;
	}

	auto prepared = image.format() == QImage::Format_ARGB32_Premultiplied
		? image
		: image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
	if (prepared.isNull() || prepared.width() <= 0 || prepared.height() <= 0) {
		return result;
	}

	const auto recognized = base::WinRT::Try([&]() -> Result {
		using winrt::Windows::Foundation::AsyncStatus;
		using winrt::Windows::Foundation::IAsyncOperation;
		using winrt::Windows::Graphics::Imaging::BitmapAlphaMode;
		using winrt::Windows::Graphics::Imaging::BitmapPixelFormat;
		using winrt::Windows::Graphics::Imaging::SoftwareBitmap;
		using winrt::Windows::Media::Ocr::OcrEngine;
		using winrt::Windows::Media::Ocr::OcrResult;
		using winrt::Windows::Security::Cryptography::CryptographicBuffer;

		auto engine = CreateOcrEngine();
		if (!engine) {
			return {};
		}

		const auto maxDim = static_cast<int>(OcrEngine::MaxImageDimension());
		if (maxDim > 0 && (prepared.width() > maxDim || prepared.height() > maxDim)) {
			prepared = prepared.scaled(
				maxDim,
				maxDim,
				Qt::KeepAspectRatio,
				Qt::SmoothTransformation);
			if (prepared.format() != QImage::Format_ARGB32_Premultiplied) {
				prepared = prepared.convertToFormat(
					QImage::Format_ARGB32_Premultiplied);
			}
		}

		const int width = prepared.width();
		const int height = prepared.height();
		if (width <= 0 || height <= 0) {
			return {};
		}

		const std::size_t rowBytes = static_cast<std::size_t>(width) * 4ULL;
		const std::size_t totalBytes = rowBytes * static_cast<std::size_t>(height);
		std::vector<std::uint8_t> packed;
		const std::uint8_t *bits = nullptr;
		if (prepared.bytesPerLine() == static_cast<int>(rowBytes)) {
			bits = reinterpret_cast<const std::uint8_t *>(prepared.constBits());
		} else {
			packed.resize(totalBytes);
			for (int y = 0; y < height; ++y) {
				std::memcpy(
					packed.data() + static_cast<std::size_t>(y) * rowBytes,
					prepared.constScanLine(y),
					rowBytes);
			}
			bits = packed.data();
		}

		const auto ibuf = CryptographicBuffer::CreateFromByteArray(
			winrt::array_view<const std::uint8_t>(
				bits,
				static_cast<std::uint32_t>(totalBytes)));
		const auto bitmap = SoftwareBitmap::CreateCopyFromBuffer(
			ibuf,
			BitmapPixelFormat::Bgra8,
			width,
			height,
			BitmapAlphaMode::Premultiplied);
		if (!bitmap) {
			return {};
		}

		auto op = engine.RecognizeAsync(bitmap);
		auto promise = std::make_shared<std::promise<OcrResult>>();
		auto future = promise->get_future();
		auto settled = std::make_shared<std::atomic<bool>>(false);
		op.Completed([promise, settled](
				const IAsyncOperation<OcrResult> &sender,
				AsyncStatus status) {
			if (settled->exchange(true)) {
				return;
			}
			if (status == AsyncStatus::Completed) {
				try {
					promise->set_value(sender.GetResults());
					return;
				} catch (...) {
				}
			}
			promise->set_value(OcrResult(nullptr));
		});
		const auto ocrResult = future.get();
		if (!ocrResult) {
			return {};
		}

		auto out = Result();
		out.coordinateSize = prepared.size();

		const auto lines = ocrResult.Lines();
		for (const auto &line : lines) {
			const auto lineHstr = line.Text();
			const auto lineText = QString::fromWCharArray(
				lineHstr.c_str(),
				static_cast<int>(lineHstr.size())).trimmed();
			if (lineText.isEmpty()) {
				continue;
			}
			std::vector<std::pair<QString, QRect>> words;
			QRect lineRect;
			for (const auto &word : line.Words()) {
				const auto wordHstr = word.Text();
				const auto wordText = QString::fromWCharArray(
					wordHstr.c_str(),
					static_cast<int>(wordHstr.size()));
				const auto rect = RectFromWinRt(word.BoundingRect());
				lineRect = lineRect.isNull() ? rect : lineRect.united(rect);
				words.emplace_back(wordText, rect);
			}
			if (lineRect.isNull()) {
				continue;
			}
			auto glyphs = BuildLineGlyphs(lineText, lineRect, words);
			out.items.push_back(RectWithText{
				.text = lineText,
				.rect = lineRect,
				.glyphs = std::move(glyphs),
			});
		}
		out.success = !out.items.empty();
		return out;
	});

	return recognized.value_or(Result{});
}

} // namespace TextRecognition
} // namespace Platform
#endif // Q_OS_WIN

#if defined(SPARK_DESKTOP_BUILD)
namespace Spark::Ui {
namespace {

void ShowSparkBox(
		Window::SessionController *controller,
		QWidget *fallbackParent,
		object_ptr<::Ui::BoxContent> box) {
	if (controller) {
		controller->show(std::move(box), ::Ui::LayerOption::KeepOther);
		return;
	}
	if (fallbackParent && Core::IsAppLaunched()) {
		if (const auto window = Core::App().findWindow(fallbackParent)) {
			window->show(std::move(box), ::Ui::LayerOption::KeepOther);
			return;
		}
	}
	::Ui::show(std::move(box), ::Ui::LayerOption::KeepOther);
}

[[nodiscard]] QString WritableModelsDir() {
	const auto dir = SparkSettings::appDataDir() + QStringLiteral("/models");
	QDir().mkpath(dir);
	return dir;
}

[[nodiscard]] QString PackagedModelsDir() {
	return QCoreApplication::applicationDirPath()
		+ QStringLiteral("/spark_runtime/models");
}

[[nodiscard]] QString ResolveExistingProfilePath(const QString &fileName) {
	const auto packaged = PackagedModelsDir() + QLatin1Char('/') + fileName;
	if (QFileInfo::exists(packaged) && QFileInfo(packaged).isFile()) {
		return packaged;
	}
	const auto userPath = WritableModelsDir() + QLatin1Char('/') + fileName;
	if (QFileInfo::exists(userPath) && QFileInfo(userPath).isFile()) {
		return userPath;
	}
	return {};
}

[[nodiscard]] bool PathsReferToSameFile(const QString &a, const QString &b) {
	if (a.isEmpty() || b.isEmpty()) {
		return false;
	}
	return QFileInfo(a).absoluteFilePath().compare(
		QFileInfo(b).absoluteFilePath(),
		Qt::CaseInsensitive) == 0;
}

struct SystemRamInfo {
	bool valid = false;
	double totalGb = 0.0;
	double availGb = 0.0;
	bool hasGpu = false;
	QString gpuName;
	double gpuVramGb = 0.0;
};

[[nodiscard]] SystemRamInfo QuerySystemRam() {
	SystemRamInfo info;
#ifdef Q_OS_WIN
	MEMORYSTATUSEX mem{};
	mem.dwLength = sizeof(mem);
	if (GlobalMemoryStatusEx(&mem)) {
		constexpr double kGiB = 1024.0 * 1024.0 * 1024.0;
		info.valid = true;
		info.totalGb = static_cast<double>(mem.ullTotalPhys) / kGiB;
		info.availGb = static_cast<double>(mem.ullAvailPhys) / kGiB;
	}
	if (HMODULE dxgiMod = LoadLibraryW(L"dxgi.dll")) {
		using CreateFactory1Fn = HRESULT(WINAPI *)(REFIID, void **);
		if (const auto createFn = reinterpret_cast<CreateFactory1Fn>(
				GetProcAddress(dxgiMod, "CreateDXGIFactory1"))) {
			IDXGIFactory1 *factory = nullptr;
			if (SUCCEEDED(createFn(__uuidof(IDXGIFactory1), reinterpret_cast<void **>(&factory))) && factory) {
				SIZE_T bestVram = 0;
				QString bestName;
				for (UINT i = 0; i < 8; ++i) {
					IDXGIAdapter1 *adapter = nullptr;
					if (factory->EnumAdapters1(i, &adapter) == DXGI_ERROR_NOT_FOUND || !adapter) {
						break;
					}
					DXGI_ADAPTER_DESC1 desc{};
					if (SUCCEEDED(adapter->GetDesc1(&desc))) {
						const bool isSoftware = (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0;
						if (!isSoftware && (desc.DedicatedVideoMemory > bestVram || bestName.isEmpty())) {
							bestVram = desc.DedicatedVideoMemory;
							bestName = QString::fromWCharArray(desc.Description).trimmed();
						}
					}
					adapter->Release();
				}
				factory->Release();
				if (!bestName.isEmpty()) {
					constexpr double kGiB = 1024.0 * 1024.0 * 1024.0;
					info.hasGpu = true;
					info.gpuName = bestName;
					info.gpuVramGb = static_cast<double>(bestVram) / kGiB;
				}
			}
		}
		FreeLibrary(dxgiMod);
	}
#endif // Q_OS_WIN
	return info;
}

enum class HubModelKind {
	Llm,
	Whisper,
};

struct HubModelProfile {
	QString id;
	QString displayName;
	QString fileName;
	QString url;
	QString sizeLabel;
	double minRamGb = 0.0;
	bool isDefault = false;
	HubModelKind kind = HubModelKind::Llm;
};

[[nodiscard]] std::vector<HubModelProfile> BuildModelProfiles() {
	return {
		{
			QStringLiteral("qwen25-0.5b"),
			QStringLiteral("Qwen2.5-0.5B-Instruct (Q4_K_M)"),
			QStringLiteral("Qwen2.5-0.5B-Instruct-Q4_K_M.gguf"),
			QString(),
			QStringLiteral("~398 MB"),
			0.0,
			true,
			HubModelKind::Llm,
		},
		{
			QStringLiteral("gemma3-1b"),
			QStringLiteral("Gemma-3-1B-IT (Q4_K_M)"),
			QStringLiteral("google_gemma-3-1b-it-Q4_K_M.gguf"),
			QStringLiteral("https://huggingface.co/bartowski/google_gemma-3-1b-it-GGUF/resolve/main/google_gemma-3-1b-it-Q4_K_M.gguf"),
			QStringLiteral("~806 MB"),
			4.0,
			false,
			HubModelKind::Llm,
		},
		{
			QStringLiteral("qwen25-1.5b"),
			QStringLiteral("Qwen2.5-1.5B-Instruct (Q4_K_M)"),
			QStringLiteral("qwen2.5-1.5b-instruct-q4_k_m.gguf"),
			QStringLiteral("https://huggingface.co/Qwen/Qwen2.5-1.5B-Instruct-GGUF/resolve/main/qwen2.5-1.5b-instruct-q4_k_m.gguf"),
			QStringLiteral("~1.12 GB"),
			6.0,
			false,
			HubModelKind::Llm,
		},
		{
			QStringLiteral("qwen3-1.7b"),
			QStringLiteral("Qwen3-1.7B (Q4_K_M)"),
			QStringLiteral("Qwen3-1.7B-Q4_K_M.gguf"),
			QStringLiteral("https://huggingface.co/Qwen/Qwen3-1.7B-GGUF/resolve/main/Qwen3-1.7B-Q4_K_M.gguf"),
			QStringLiteral("~1.28 GB"),
			6.0,
			false,
			HubModelKind::Llm,
		},
		{
			QStringLiteral("qwen25-3b"),
			QStringLiteral("Qwen2.5-3B-Instruct (Q4_K_M)"),
			QStringLiteral("qwen2.5-3b-instruct-q4_k_m.gguf"),
			QStringLiteral("https://huggingface.co/Qwen/Qwen2.5-3B-Instruct-GGUF/resolve/main/qwen2.5-3b-instruct-q4_k_m.gguf"),
			QStringLiteral("~2.10 GB"),
			8.0,
			false,
			HubModelKind::Llm,
		},
		{
			QStringLiteral("whisper-small"),
			QStringLiteral("Whisper Small Multilingual (ggml-small.bin)"),
			QStringLiteral("ggml-small.bin"),
			QStringLiteral("https://huggingface.co/ggerganov/whisper.cpp/resolve/main/ggml-small.bin"),
			QStringLiteral("~488 MB"),
			0.0,
			false,
			HubModelKind::Whisper,
		},
		{
			QStringLiteral("whisper-large-v3-turbo"),
			QStringLiteral("Whisper Large-v3-Turbo Q5_0 (ggml-large-v3-turbo-q5_0.bin)"),
			QStringLiteral("ggml-large-v3-turbo-q5_0.bin"),
			QStringLiteral("https://huggingface.co/ggerganov/whisper.cpp/resolve/main/ggml-large-v3-turbo-q5_0.bin"),
			QStringLiteral("~574 MB"),
			4.0,
			false,
			HubModelKind::Whisper,
		},
	};
}

[[nodiscard]] QString NormalizeDigestText(const QString &raw) {
	static const QRegularExpression kUrlRegex(
		QStringLiteral(R"(https?://\S+)"),
		QRegularExpression::CaseInsensitiveOption);
	static const QRegularExpression kPunctRegex(
		QStringLiteral(R"([^\p{L}\p{N}\s]+)"));
	auto clean = raw.toLower();
	clean.remove(kUrlRegex);
	clean.replace(kPunctRegex, QStringLiteral(" "));
	return clean.simplified();
}

[[nodiscard]] std::vector<std::uint64_t> BuildWordShingles(const QString &normalized) {
	if (normalized.isEmpty()) {
		return {};
	}
	const auto words = normalized.split(QLatin1Char(' '), Qt::SkipEmptyParts);
	if (words.isEmpty()) {
		return {};
	}
	std::vector<std::uint64_t> hashes;
	const auto hashStr = [](const QString &s) -> std::uint64_t {
		const QByteArray utf8 = s.toUtf8();
		std::uint64_t h = 14695981039346656037ULL;
		for (const char ch : utf8) {
			h ^= static_cast<unsigned char>(ch);
			h *= 1099511628211ULL;
		}
		return h;
	};
	if (words.size() < 3) {
		hashes.reserve(static_cast<std::size_t>(words.size()));
		for (const auto &w : words) {
			hashes.push_back(hashStr(w));
		}
	} else {
		hashes.reserve(static_cast<std::size_t>(words.size() - 2));
		for (int i = 0; i + 2 < words.size(); ++i) {
			hashes.push_back(hashStr(
				words[i] + QLatin1Char(' ') + words[i + 1] + QLatin1Char(' ') + words[i + 2]));
		}
	}
	std::sort(hashes.begin(), hashes.end());
	hashes.erase(std::unique(hashes.begin(), hashes.end()), hashes.end());
	return hashes;
}

[[nodiscard]] double ShingleJaccard(
		const std::vector<std::uint64_t> &a,
		const std::vector<std::uint64_t> &b) {
	if (a.empty() || b.empty()) {
		return 0.0;
	}
	std::size_t i = 0;
	std::size_t j = 0;
	std::size_t inter = 0;
	while (i < a.size() && j < b.size()) {
		if (a[i] == b[j]) {
			++inter;
			++i;
			++j;
		} else if (a[i] < b[j]) {
			++i;
		} else {
			++j;
		}
	}
	const std::size_t uni = a.size() + b.size() - inter;
	return uni > 0 ? static_cast<double>(inter) / static_cast<double>(uni) : 0.0;
}

[[nodiscard]] bool IsNonZeroEmbedding(const Embedding &emb) {
	if (emb.size() != kEmbeddingDimensions) {
		return false;
	}
	for (const auto v : emb) {
		if (v != 0) {
			return true;
		}
	}
	return false;
}

[[nodiscard]] float EmbeddingCosine(const Embedding &a, const Embedding &b) {
	if (a.size() != kEmbeddingDimensions || b.size() != kEmbeddingDimensions) {
		return 0.0F;
	}
	double dot = 0.0;
	double normA = 0.0;
	double normB = 0.0;
	for (std::size_t i = 0; i < kEmbeddingDimensions; ++i) {
		const double va = static_cast<double>(a[i]);
		const double vb = static_cast<double>(b[i]);
		dot += va * vb;
		normA += va * va;
		normB += vb * vb;
	}
	if (normA <= 0.0 || normB <= 0.0) {
		return 0.0F;
	}
	return static_cast<float>(dot / (std::sqrt(normA) * std::sqrt(normB)));
}

struct CollectedUnreadItem {
	PeerId peerId = 0;
	MsgId msgId = 0;
	SenderId senderId = 0;
	TimeId date = 0;
	QString chatTitle;
	QString senderName;
	QString text;
	bool isChannel = false;
};

struct DedupedBriefingItem {
	CollectedUnreadItem item;
	QString normalized;
	std::vector<std::uint64_t> shingles;
	Embedding embedding;
	QStringList alsoInChats;
};

struct UnreadCollectionResult {
	QVector<CollectedUnreadItem> items;
	int unreadChatCount = 0;
};

[[nodiscard]] QString ExtractUnreadItemText(not_null<HistoryItem*> item) {
	const auto direct = item->originalText().text.trimmed();
	if (!direct.isEmpty()) {
		return direct;
	}
	if (const auto group = item->history()->owner().groups().find(item)) {
		const auto groupText = ::HistoryGroupText(group).rich.text.trimmed();
		if (!groupText.isEmpty()) {
			return groupText;
		}
	}
	return {};
}

[[nodiscard]] UnreadCollectionResult CollectUnreadFromSession(
		not_null<Main::Session*> session,
		bool skipMuted,
		bool includeArchived) {
	constexpr int kMaxDialogs = 25;
	constexpr int kMaxMessages = 80;
	constexpr int kInitialPerDialogCap = 6;

	UnreadCollectionResult collected;
	std::vector<not_null<History*>> dialogs;
	std::set<PeerId> seenPeers;

	auto gatherFromList = [&](not_null<Dialogs::IndexedList*> list) {
		for (const auto &row : list->all()) {
			if (int(dialogs.size()) >= kMaxDialogs) {
				break;
			}
			const auto history = row->history();
			if (!history || !history->peer) {
				continue;
			}
			if (skipMuted && history->muted()) {
				continue;
			}
			if (history->unreadCount() <= 0 && !history->unreadMark()) {
				continue;
			}
			const auto pid = static_cast<PeerId>(history->peer->id.value);
			if (!seenPeers.insert(pid).second) {
				continue;
			}
			dialogs.push_back(history);
		}
	};

	gatherFromList(session->data().chatsList(nullptr)->indexed());
	if (includeArchived && int(dialogs.size()) < kMaxDialogs) {
		if (const auto archive = session->data().folderLoaded(Data::Folder::kId)) {
			gatherFromList(archive->chatsList()->indexed());
		}
	}

	collected.unreadChatCount = static_cast<int>(dialogs.size());
	if (dialogs.empty()) {
		return collected;
	}

	struct DialogMessages {
		std::vector<CollectedUnreadItem> entries;
	};
	std::vector<DialogMessages> perDialog;
	perDialog.reserve(dialogs.size());

	for (const auto history : dialogs) {
		DialogMessages bucket;
		const auto chatTitle = history->peer->name();
		const auto peerId = static_cast<PeerId>(history->peer->id.value);
		const auto isChannel = history->peer->isBroadcast();
		const auto readTill = history->inboxReadTillId();
		const auto unreadLimit = history->unreadCount() > 0
			? (std::min)(history->unreadCount(), 20)
			: 3;

		std::set<MsgId> seenMsgs;
		for (auto bIt = history->blocks.rbegin();
				bIt != history->blocks.rend()
					&& int(bucket.entries.size()) < unreadLimit;
				++bIt) {
			const auto &block = *bIt;
			if (!block) {
				continue;
			}
			for (auto mIt = block->messages.rbegin();
					mIt != block->messages.rend()
						&& int(bucket.entries.size()) < unreadLimit;
					++mIt) {
				const auto &view = *mIt;
				if (!view) {
					continue;
				}
				HistoryItem *item = view->data();
				if (!item || !item->isRegular() || item->isSparkDeleted() || item->out()) {
					continue;
				}
				if (readTill.bare > 0 && item->id.bare <= readTill.bare) {
					break;
				}
				const auto mid = static_cast<MsgId>(item->id.bare);
				if (!seenMsgs.insert(mid).second) {
					continue;
				}
				const auto text = ExtractUnreadItemText(item);
				if (text.isEmpty()) {
					continue;
				}
				const auto fromPeer = item->from();
				bucket.entries.push_back(CollectedUnreadItem{
					.peerId = peerId,
					.msgId = mid,
					.senderId = fromPeer
						? static_cast<SenderId>(fromPeer->id.value)
						: 0,
					.date = item->date(),
					.chatTitle = chatTitle,
					.senderName = fromPeer ? fromPeer->name() : chatTitle,
					.text = text.left(1200),
					.isChannel = isChannel,
				});
			}
		}

		if (bucket.entries.empty()) {
			if (HistoryItem *lastItem = history->chatListMessage()) {
				if (lastItem->isRegular() && !lastItem->isSparkDeleted() && !lastItem->out()) {
					const auto text = ExtractUnreadItemText(lastItem);
					if (!text.isEmpty()) {
						const auto fromPeer = lastItem->from();
						bucket.entries.push_back(CollectedUnreadItem{
							.peerId = peerId,
							.msgId = static_cast<MsgId>(lastItem->id.bare),
							.senderId = fromPeer
								? static_cast<SenderId>(fromPeer->id.value)
								: 0,
							.date = lastItem->date(),
							.chatTitle = chatTitle,
							.senderName = fromPeer ? fromPeer->name() : chatTitle,
							.text = text.left(1200),
							.isChannel = isChannel,
						});
					}
				}
			}
		}

		if (!bucket.entries.empty()) {
			perDialog.push_back(std::move(bucket));
		}
	}

	// Pass 1: fair cap per dialog so every unread chat is represented.
	std::vector<std::size_t> taken(perDialog.size(), 0);
	for (std::size_t d = 0;
			d < perDialog.size() && collected.items.size() < kMaxMessages;
			++d) {
		const auto &entries = perDialog[d].entries;
		const std::size_t takeCount = (std::min)(
			entries.size(),
			static_cast<std::size_t>(kInitialPerDialogCap));
		for (std::size_t k = 0;
				k < takeCount && collected.items.size() < kMaxMessages;
				++k) {
			collected.items.push_back(entries[k]);
			taken[d] = k + 1;
		}
	}

	// Pass 2: fill any remaining budget up to 80 messages.
	for (std::size_t d = 0;
			d < perDialog.size() && collected.items.size() < kMaxMessages;
			++d) {
		const auto &entries = perDialog[d].entries;
		for (std::size_t k = taken[d];
				k < entries.size() && collected.items.size() < kMaxMessages;
				++k) {
			collected.items.push_back(entries[k]);
		}
	}

	return collected;
}

[[nodiscard]] QString BuildFallbackDigestMarkdown(
		const std::vector<DedupedBriefingItem> &kept) {
	if (kept.empty()) {
		return Spark::Tr(
			"No unread text messages found.",
			"Непрочитанные текстовые сообщения не найдены.",
			"Keine ungelesenen Textnachrichten gefunden.");
	}

	struct ChatGroup {
		QString chatTitle;
		std::vector<const DedupedBriefingItem*> entries;
	};
	std::vector<ChatGroup> groups;
	std::map<PeerId, std::size_t> groupIndex;

	for (const auto &entry : kept) {
		const auto it = groupIndex.find(entry.item.peerId);
		if (it == groupIndex.end()) {
			groupIndex.emplace(entry.item.peerId, groups.size());
			groups.push_back(ChatGroup{
				.chatTitle = entry.item.chatTitle,
				.entries = { &entry },
			});
		} else {
			groups[it->second].entries.push_back(&entry);
		}
	}

	QStringList out;
	out.push_back(Spark::Tr(
		"### Morning Briefing (Grouped Summary)",
		"### Утренний дайджест (сводка по чатам)",
		"### Morgen-Briefing (gruppierte Übersicht)"));
	out.push_back(QString());

	for (const auto &group : groups) {
		out.push_back(QStringLiteral("**%1**").arg(group.chatTitle));
		for (const auto *entry : group.entries) {
			const auto snippet = entry->item.text.simplified().left(240);
			const auto timeStr = entry->item.date > 0
				? QLocale().toString(
					QDateTime::fromSecsSinceEpoch(entry->item.date)
						.toLocalTime()
						.time(),
					QLocale::ShortFormat)
				: QString();
			QString line = entry->item.isChannel
				? QStringLiteral("• %1").arg(snippet)
				: QStringLiteral("• %1: %2").arg(entry->item.senderName, snippet);
			if (!timeStr.isEmpty()) {
				line += QStringLiteral(" (%1)").arg(timeStr);
			}
			if (!entry->alsoInChats.isEmpty()) {
				line += Spark::Tr(
					" [also in: %1]",
					" [также в: %1]",
					" [auch in: %1]").arg(entry->alsoInChats.join(QStringLiteral(", ")));
			}
			out.push_back(std::move(line));
		}
		out.push_back(QString());
	}
	return out.join(QLatin1Char('\n')).trimmed();
}

[[nodiscard]] QString BuildBriefingPrompt(
		const std::vector<DedupedBriefingItem> &kept,
		int totalUnread,
		int chatCount,
		int mergedCount) {
	constexpr int kMaxPromptItems = 40;
	constexpr int kMaxTotalChars = 5600;

	QStringList lines;
	int usedChars = 0;
	const int take = (std::min)(kMaxPromptItems, static_cast<int>(kept.size()));
	for (int i = 0; i < take; ++i) {
		const auto &entry = kept[static_cast<std::size_t>(i)];
		const auto snippet = entry.item.text.simplified().left(200);
		QString line = QStringLiteral("[%1] %2: %3")
			.arg(entry.item.chatTitle, entry.item.senderName, snippet);
		if (!entry.alsoInChats.isEmpty()) {
			line += QStringLiteral(" (cross-posted in %1)")
				.arg(entry.alsoInChats.join(QStringLiteral(", ")));
		}
		if (usedChars + line.size() > kMaxTotalChars && !lines.isEmpty()) {
			break;
		}
		usedChars += line.size();
		lines.push_back(std::move(line));
	}

	const QString targetLang = SparkSettings::aiTargetLanguage();
	const QString sys = QStringLiteral(
		"You are Spark's privacy-first on-device Morning Briefing assistant. "
		"Summarize the unread messages in %1 using clean Markdown sections: "
		"1) Key Highlights & News, 2) Direct Action Items & Questions, "
		"3) Chat-by-Chat Notes. Keep names, numbers, and links accurate. "
		"Do not invent facts. Output ONLY the briefing.")
		.arg(targetLang);
	const QString user = QStringLiteral(
		"Unread summary input (%1 unread messages across %2 chats, %3 duplicate reposts merged):\n%4")
		.arg(totalUnread)
		.arg(chatCount)
		.arg(mergedCount)
		.arg(lines.join(QLatin1Char('\n')));
	return LlamaEngine::buildChatPrompt(sys, user);
}

} // namespace

// #7 Local Offline Image OCR (Windows.Media.Ocr)
void ShowImageOcrResultBox(
		Window::SessionController *controller,
		const QImage &image,
		QWidget *fallbackParent,
		PeerId sourcePeerId,
		MsgId sourceMsgId,
		TopicRootId sourceTopicRootId) {
	if (SparkSettings::streamerMode()) {
		return;
	}

	const auto accountId = controller
		? static_cast<AccountId>(controller->session().userId().bare)
		: AccountId(0);

	auto box = Box([=](not_null<::Ui::GenericBox*> box) {
		struct OcrState {
			QString extractedText;
			QString translatedText;
			bool finished = false;
			bool translating = false;
			std::shared_ptr<std::atomic<bool>> cancelled =
				std::make_shared<std::atomic<bool>>(false);
			~OcrState() {
				cancelled->store(true, std::memory_order_release);
			}
		};
		const auto state = box->lifetime().make_state<OcrState>();

		box->setTitle(Spark::TrValue(
			"Spark Image OCR",
			"Распознавание текста (Spark OCR)",
			"Spark Bild-OCR"));
		box->setWidth(st::boxWideWidth);

		const auto statusLabel = box->addRow(
			object_ptr<::Ui::FlatLabel>(
				box,
				Spark::TrValue(
					"Recognizing text locally via Windows OCR…",
					"Локальное распознавание текста через Windows OCR…",
					"Text wird lokal über Windows OCR erkannt…"),
				st::boxDividerLabel),
			st::boxRowPadding);

		const auto textField = box->addRow(
			object_ptr<::Ui::InputField>(
				box,
				st::defaultInputField,
				::Ui::InputField::Mode::MultiLine,
				Spark::TrValue(
					"Extracted text will appear here…",
					"Распознанный текст появится здесь…",
					"Erkannter Text erscheint hier…"),
				QString()),
			st::boxRowPadding);
		textField->rawTextEdit()->setReadOnly(true);
		textField->setMinHeight(160);
		textField->setMaxHeight(280);

		const auto translateWrap = box->addRow(
			object_ptr<::Ui::SlideWrap<::Ui::VerticalLayout>>(
				box,
				object_ptr<::Ui::VerticalLayout>(box)),
			style::margins());
		const auto translateLayout = translateWrap->entity();
		const auto translateStatus = translateLayout->add(
			object_ptr<::Ui::FlatLabel>(
				translateLayout,
				Spark::TrValue(
					"Spark AI Translation",
					"Перевод Spark AI",
					"Spark AI-Übersetzung"),
				st::boxDividerLabel),
			st::boxRowPadding);
		const auto translatedField = translateLayout->add(
			object_ptr<::Ui::InputField>(
				translateLayout,
				st::defaultInputField,
				::Ui::InputField::Mode::MultiLine,
				Spark::TrValue(
					"Local AI translation…",
					"Локальный ИИ-перевод…",
					"Lokale KI-Übersetzung…"),
				QString()),
			st::boxRowPadding);
		translatedField->rawTextEdit()->setReadOnly(true);
		translatedField->setMinHeight(100);
		translatedField->setMaxHeight(200);
		translateWrap->toggle(false, anim::type::instant);

		const auto translateBtn = ::Settings::AddButtonWithIcon(
			box->verticalLayout(),
			Spark::TrValue(
				"Translate Text (Spark AI)",
				"Перевести текст (Spark AI)",
				"Text übersetzen (Spark AI)"),
			st::settingsButton,
			{ &st::menuIconTranslate });
		translateBtn->setClickedCallback([boxWeak = base::make_weak(box.get()), state, translateWrap, translateStatus, translatedField] {
			const auto strongBox = boxWeak.get();
			if (!strongBox || state->translating) {
				return;
			}
			const auto srcText = state->extractedText.trimmed();
			if (srcText.isEmpty()) {
				strongBox->showToast(Spark::Tr(
					"Wait for OCR text extraction first.",
					"Сначала дождитесь завершения OCR.",
					"Bitte zuerst auf den OCR-Text warten."));
				return;
			}
			const auto modelPath = SparkSettings::llmModelPath();
			if (modelPath.isEmpty() || !QFileInfo::exists(modelPath)) {
				strongBox->showToast(Spark::Tr(
					"Local AI model is not configured on disk.",
					"Локальная ИИ-модель не найдена на диске.",
					"Lokales KI-Modell wurde nicht gefunden."));
				return;
			}
			state->translating = true;
			translateWrap->toggle(true, anim::type::normal);
			const auto targetLang = SparkSettings::aiTargetLanguage();
			translateStatus->setText(Spark::Tr(
				"Translating locally to %1…",
				"Локальный перевод на %1…",
				"Lokale Übersetzung nach %1…").arg(targetLang));
			translatedField->clear();

			const auto cancelled = state->cancelled;
			crl::async([boxWeak, state, cancelled, translateStatus, translatedField, modelPath, srcText, targetLang] {
				if (cancelled->load(std::memory_order_acquire)) {
					return;
				}
				if (!LlamaEngine::instance().loadModel(modelPath)) {
					crl::on_main(boxWeak, [boxWeak, state, cancelled, translateStatus] {
						if (!boxWeak.get() || cancelled->load(std::memory_order_acquire)) {
							return;
						}
						state->translating = false;
						translateStatus->setText(Spark::Tr(
							"Failed to load local AI model.",
							"Не удалось загрузить локальную ИИ-модель.",
							"Lokales KI-Modell konnte nicht geladen werden."));
					});
					return;
				}
				const auto prompt = LlamaEngine::buildChatPrompt(
					QStringLiteral("Translate the following OCR text accurately into %1. Output ONLY the translation.").arg(targetLang),
					srcText.left(2400));
				auto acc = std::make_shared<QString>();
				const auto out = LlamaEngine::instance().generate(
					prompt,
					[boxWeak, cancelled, translatedField, acc](QString piece) -> bool {
						if (cancelled->load(std::memory_order_acquire)) {
							return false;
						}
						if (!piece.isEmpty()) {
							acc->append(piece);
							const auto snap = acc->trimmed();
							crl::on_main(boxWeak, [boxWeak, cancelled, translatedField, snap] {
								if (boxWeak.get() && !cancelled->load(std::memory_order_acquire)) {
									translatedField->setText(snap);
								}
							});
						}
						return !cancelled->load(std::memory_order_acquire);
					},
					384).trimmed();
				crl::on_main(boxWeak, [boxWeak, state, cancelled, translateStatus, translatedField, targetLang, out] {
					if (!boxWeak.get() || cancelled->load(std::memory_order_acquire)) {
						return;
					}
					state->translating = false;
					state->translatedText = out;
					translatedField->setText(out);
					translateStatus->setText(Spark::Tr(
						"Spark AI Translation (%1)",
						"Перевод Spark AI (%1)",
						"Spark AI-Übersetzung (%1)").arg(targetLang));
				});
			});
		});

		box->addLeftButton(
			Spark::TrValue(
				"Copy All Text",
				"Копировать весь текст",
				"Gesamten Text kopieren"),
			[=] {
				const auto toCopy = !state->translatedText.trimmed().isEmpty()
					? (state->extractedText.trimmed()
						+ QStringLiteral("\n\n---\n")
						+ state->translatedText.trimmed())
					: state->extractedText.trimmed();
				if (toCopy.isEmpty()) {
					box->showToast(Spark::Tr(
						"No recognized text to copy.",
						"Нет распознанного текста для копирования.",
						"Kein erkannter Text zum Kopieren vorhanden."));
					return;
				}
				QGuiApplication::clipboard()->setText(toCopy);
				box->showToast(Spark::Tr(
					"Extracted text copied to clipboard.",
					"Распознанный текст скопирован в буфер обмена.",
					"Erkannter Text in die Zwischenablage kopiert."));
			});

		box->addButton(
			Spark::TrValue("Close", "Закрыть", "Schließen"),
			[=] {
				box->closeBox();
			});

		if (image.isNull()) {
			state->finished = true;
			statusLabel->setText(Spark::Tr(
				"No image data available for OCR.",
				"Нет данных изображения для OCR.",
				"Keine Bilddaten für OCR verfügbar."));
			return;
		}

#ifndef Q_OS_WIN
		state->finished = true;
		statusLabel->setText(Spark::Tr(
			"Offline Windows OCR is only available on Windows.",
			"Офлайн Windows OCR доступен только в Windows.",
			"Offline-Windows-OCR ist nur unter Windows verfügbar."));
#else // Q_OS_WIN
		if (!Platform::TextRecognition::IsAvailable()) {
			state->finished = true;
			statusLabel->setText(Spark::Tr(
				"Windows OCR engine is unavailable on this system (no OCR language pack installed).",
				"Движок Windows OCR недоступен в этой системе (не установлен языковой пакет OCR).",
				"Die Windows-OCR-Engine ist auf diesem System nicht verfügbar (kein OCR-Sprachpaket installiert)."));
			return;
		}

		box->showLoading(true);
		const QImage imageCopy = image;
		const auto cancelled = state->cancelled;
		crl::async([boxWeak = base::make_weak(box.get()), state, cancelled, statusLabel, textField, imageCopy, accountId, sourcePeerId, sourceMsgId, sourceTopicRootId] {
			const auto ocr = Platform::TextRecognition::RecognizeText(imageCopy);
			QStringList lines;
			lines.reserve(static_cast<int>(ocr.items.size()));
			for (const auto &item : ocr.items) {
				const auto line = item.text.trimmed();
				if (!line.isEmpty()) {
					lines.push_back(line);
				}
			}
			const QString combined = lines.join(QLatin1Char('\n'));
			bool indexedInFts = false;
			if (ocr.success
				&& !combined.isEmpty()
				&& accountId != 0
				&& sourcePeerId != 0
				&& sourceMsgId != 0
				&& StorageQueue::instance().isMounted()) {
				FtsRecord rec;
				rec.accountId = accountId;
				rec.peerId = sourcePeerId;
				rec.msgId = sourceMsgId;
				rec.topicRootId = sourceTopicRootId;
				rec.textPlain = QStringLiteral("[OCR] ") + combined.left(4000);
				StorageQueue::instance().upsertMessageIndex(std::move(rec), sourceTopicRootId);
				indexedInFts = true;
			}

			crl::on_main(boxWeak, [
					boxWeak,
					state,
					cancelled,
					statusLabel,
					textField,
					ocrSuccess = ocr.success,
					lineCount = lines.size(),
					indexedInFts,
					combined] {
				const auto strongBox = boxWeak.get();
				if (!strongBox || cancelled->load(std::memory_order_acquire)) {
					return;
				}
				state->finished = true;
				strongBox->showLoading(false);
				if (!ocrSuccess || combined.isEmpty()) {
					statusLabel->setText(Spark::Tr(
						"No readable text detected in this image.",
						"На этом изображении не обнаружено читаемого текста.",
						"In diesem Bild wurde kein lesbarer Text erkannt."));
					textField->clear();
					return;
				}
				state->extractedText = combined;
				auto msg = Spark::Tr(
					"Extracted %1 lines (%2 characters) offline via Windows OCR.",
					"Извлечено строк: %1 (символов: %2) офлайн через Windows OCR.",
					"%1 Zeilen (%2 Zeichen) offline über Windows OCR erkannt.")
					.arg(lineCount)
					.arg(combined.size());
				if (indexedInFts) {
					msg += Spark::Tr(
						" · Indexed for Ctrl+K search",
						" · Проиндексировано для поиска Ctrl+K",
						" · Für Ctrl+K-Suche indexiert");
				}
				statusLabel->setText(msg);
				textField->setText(combined);
			});
		});
#endif // Q_OS_WIN
	});

	ShowSparkBox(controller, fallbackParent, std::move(box));
}

// #11 Built-in AI Model Hub & Hardware Speed Benchmark
void ShowAiModelHubBox(
		Window::SessionController *controller,
		QWidget *fallbackParent) {
	auto box = Box([=](not_null<::Ui::GenericBox*> box) {
		struct ProfileWidgets {
			HubModelProfile profile;
			rpl::variable<QString> statusText;
			::Ui::SlideWrap<::Ui::VerticalLayout> *downloadWrap = nullptr;
			::Ui::SlideWrap<::Ui::VerticalLayout> *cancelWrap = nullptr;
			::Ui::SlideWrap<::Ui::VerticalLayout> *activateWrap = nullptr;
			::Ui::SlideWrap<::Ui::VerticalLayout> *deleteWrap = nullptr;
			QPointer<QNetworkReply> activeReply;
			std::shared_ptr<QFile> partFile;
			QString partPath;
			QString targetPath;
			bool downloading = false;
			bool cancelRequested = false;
			qint64 bytesReceived = 0;
			qint64 bytesTotal = 0;
		};

		struct HubState {
			QNetworkAccessManager network;
			SystemRamInfo ram = QuerySystemRam();
			QString modelsDir = WritableModelsDir();
			std::vector<std::unique_ptr<ProfileWidgets>> rows;
			rpl::variable<QString> benchmarkStatus;
			bool benchmarkRunning = false;
			std::shared_ptr<std::atomic<bool>> destroyed =
				std::make_shared<std::atomic<bool>>(false);

			~HubState() {
				destroyed->store(true, std::memory_order_release);
				for (auto &row : rows) {
					if (row && row->activeReply) {
						row->cancelRequested = true;
						row->activeReply->abort();
						row->activeReply->deleteLater();
						row->activeReply = nullptr;
					}
					if (row && row->partFile) {
						row->partFile->close();
						row->partFile.reset();
						if (!row->partPath.isEmpty()) {
							QFile::remove(row->partPath);
						}
					}
				}
			}
		};

		const auto state = box->lifetime().make_state<HubState>();
		state->benchmarkStatus = Spark::Tr(
			"Ready — click above to measure local token generation speed.",
			"Готово — нажмите выше, чтобы измерить локальную скорость генерации токенов.",
			"Bereit — oben klicken, um die lokale Token-Geschwindigkeit zu messen.");

		box->setTitle(Spark::TrValue(
			"AI Model Hub & Benchmark",
			"Центр ИИ-моделей и бенчмарк",
			"KI-Modell-Hub & Benchmark"));
		box->setWidth(st::boxWideWidth);

		const auto layout = box->verticalLayout();

		// Hardware & Models Directory info
		::Ui::AddSubsectionTitle(
			layout,
			Spark::TrValue(
				"Hardware & Runtime",
				"Оборудование и среда",
				"Hardware & Laufzeit"));

		const auto ramText = state->ram.valid
			? Spark::Tr(
				"System RAM: %1 GB total · %2 GB available",
				"Оперативная память: %1 ГБ всего · %2 ГБ доступно",
				"Arbeitsspeicher: %1 GB gesamt · %2 GB verfügbar")
				.arg(QString::number(state->ram.totalGb, 'f', 1))
				.arg(QString::number(state->ram.availGb, 'f', 1))
			: Spark::Tr(
				"System RAM: unknown",
				"Оперативная память: неизвестно",
				"Arbeitsspeicher: unbekannt");

		const auto ramLabel = box->addRow(
			object_ptr<::Ui::FlatLabel>(box, rpl::single(ramText), st::boxLabel),
			st::boxRowPadding);
		ramLabel->setSelectable(true);

		const auto gpuText = state->ram.hasGpu
			? Spark::Tr(
				"GPU: %1 · %2 GB VRAM",
				"Видеокарта: %1 · %2 ГБ VRAM",
				"GPU: %1 · %2 GB VRAM")
				.arg(state->ram.gpuName)
				.arg(QString::number(state->ram.gpuVramGb, 'f', 1))
			: Spark::Tr(
				"GPU: CPU / Integrated fallback",
				"Видеокарта: CPU / встроенная графика",
				"GPU: CPU / Integrierte Grafik");
		const auto gpuLabel = box->addRow(
			object_ptr<::Ui::FlatLabel>(box, rpl::single(gpuText), st::boxDividerLabel),
			st::boxRowPadding);
		gpuLabel->setSelectable(true);

		const auto dirLabel = box->addRow(
			object_ptr<::Ui::FlatLabel>(
				box,
				rpl::single(Spark::Tr(
					"Models folder: %1",
					"Папка моделей: %1",
					"Modellordner: %1").arg(state->modelsDir)),
				st::boxDividerLabel),
			st::boxRowPadding);
		dirLabel->setSelectable(true);

		// 1-Click Benchmark
		const auto benchBtn = ::Settings::AddButtonWithIcon(
			layout,
			Spark::TrValue(
				"Run 1-Click Inference Speed Benchmark (tok/s)",
				"Запустить бенчмарк скорости ИИ в 1 клик (токен/с)",
				"1-Klick-Inferenz-Benchmark starten (Tok/s)"),
			st::settingsButton,
			{ &st::menuIconPowerUsage });

		box->addRow(
			object_ptr<::Ui::FlatLabel>(
				box,
				state->benchmarkStatus.value(),
				st::boxDividerLabel),
			st::boxRowPadding);

		const auto refreshRows = [=] {
			const auto activeLlm = SparkSettings::llmModelPath();
			const auto activeWhisper = SparkSettings::whisperModelPath();
			const bool llmLoaded = LlamaEngine::instance().ready();
			const bool whisperLoaded = WhisperEngine::instance().ready();

			for (auto &rowPtr : state->rows) {
				auto &r = *rowPtr;
				const auto existingPath = ResolveExistingProfilePath(r.profile.fileName);
				const bool onDisk = !existingPath.isEmpty();
				const auto &activePath = (r.profile.kind == HubModelKind::Llm)
					? activeLlm
					: activeWhisper;
				const bool isActive = onDisk && PathsReferToSameFile(existingPath, activePath);
				const bool isEngineReady = (r.profile.kind == HubModelKind::Llm)
					? llmLoaded
					: whisperLoaded;

				QString statusLine;
				if (r.downloading) {
					const double recMb = static_cast<double>(r.bytesReceived)
						/ (1024.0 * 1024.0);
					if (r.bytesTotal > 0) {
						const double totMb = static_cast<double>(r.bytesTotal)
							/ (1024.0 * 1024.0);
						const int pct = static_cast<int>(
							(r.bytesReceived * 100LL) / r.bytesTotal);
						statusLine = Spark::Tr(
							"%1 · Downloading: %2 / %3 MB (%4%)",
							"%1 · Загрузка: %2 / %3 МБ (%4%)",
							"%1 · Lädt herunter: %2 / %3 MB (%4%)")
							.arg(r.profile.sizeLabel)
							.arg(QString::number(recMb, 'f', 1))
							.arg(QString::number(totMb, 'f', 1))
							.arg(pct);
					} else {
						statusLine = Spark::Tr(
							"%1 · Downloading: %2 MB…",
							"%1 · Загрузка: %2 МБ…",
							"%1 · Lädt herunter: %2 MB…")
							.arg(r.profile.sizeLabel)
							.arg(QString::number(recMb, 'f', 1));
					}
				} else if (isActive) {
					statusLine = isEngineReady
						? Spark::Tr(
							"%1 · Active & Loaded ✓",
							"%1 · Активна и загружена ✓",
							"%1 · Aktiv & geladen ✓").arg(r.profile.sizeLabel)
						: Spark::Tr(
							"%1 · Active (On disk ✓)",
							"%1 · Активна (На диске ✓)",
							"%1 · Aktiv (Auf Datenträger ✓)").arg(r.profile.sizeLabel);
				} else if (onDisk) {
					statusLine = Spark::Tr(
						"%1 · Downloaded (Ready to activate)",
						"%1 · Скачана (Готова к активации)",
						"%1 · Heruntergeladen (Bereit zum Aktivieren)")
						.arg(r.profile.sizeLabel);
				} else {
					statusLine = Spark::Tr(
						"%1 · Not downloaded",
						"%1 · Не скачана",
						"%1 · Nicht heruntergeladen").arg(r.profile.sizeLabel);
				}

				if (r.profile.minRamGb > 0.0
					&& state->ram.valid
					&& state->ram.totalGb < r.profile.minRamGb) {
					statusLine += QLatin1Char('\n') + Spark::Tr(
						"⚠ Warning: Recommended >= %1 GB RAM (you have %2 GB).",
						"⚠ Внимание: рекомендуется >= %1 ГБ ОЗУ (у вас %2 ГБ).",
						"⚠ Warnung: Empfohlen >= %1 GB RAM (vorhanden: %2 GB).")
						.arg(QString::number(r.profile.minRamGb, 'f', 0))
						.arg(QString::number(state->ram.totalGb, 'f', 1));
				}

				r.statusText = statusLine;

				if (!r.profile.isDefault) {
					if (r.downloadWrap) {
						r.downloadWrap->toggle(
							!r.downloading && !onDisk,
							anim::type::instant);
					}
					if (r.cancelWrap) {
						r.cancelWrap->toggle(r.downloading, anim::type::instant);
					}
					if (r.activateWrap) {
						r.activateWrap->toggle(
							!r.downloading && onDisk && !isActive,
							anim::type::instant);
					}
					if (r.deleteWrap) {
						const auto packagedPath = PackagedModelsDir() + QLatin1Char('/') + r.profile.fileName;
						const bool isPackaged = PathsReferToSameFile(existingPath, packagedPath);
						r.deleteWrap->toggle(
							!r.downloading && onDisk && !isPackaged,
							anim::type::instant);
					}
				}
			}
		};

		benchBtn->setClickedCallback([boxWeak = base::make_weak(box.get()), benchBtn, state, refreshRows] {
			if (state->benchmarkRunning) {
				return;
			}
			state->benchmarkRunning = true;
			benchBtn->setDisabled(true);
			state->benchmarkStatus = Spark::Tr(
				"Running benchmark on active LLM…",
				"Выполняется бенчмарк активной LLM…",
				"Benchmark auf aktivem LLM läuft…");

			const auto modelPath = SparkSettings::llmModelPath();
			const auto destroyed = state->destroyed;
			crl::async([boxWeak, benchBtn, state, destroyed, refreshRows, modelPath] {
				if (destroyed->load(std::memory_order_acquire)) {
					return;
				}
				const bool loaded = LlamaEngine::instance().loadModel(modelPath);
				if (!loaded) {
					crl::on_main(boxWeak, [boxWeak, benchBtn, state, destroyed] {
						if (!boxWeak.get() || destroyed->load(std::memory_order_acquire)) {
							return;
						}
						state->benchmarkRunning = false;
						benchBtn->setDisabled(false);
						state->benchmarkStatus = Spark::Tr(
							"Benchmark unavailable: no valid GGUF LLM found on disk.",
							"Бенчмарк недоступен: валидная модель GGUF не найдена на диске.",
							"Benchmark nicht verfügbar: Kein gültiges GGUF-LLM gefunden.");
					});
					return;
				}

				const auto prompt = LlamaEngine::buildChatPrompt(
					QStringLiteral("You are a concise assistant."),
					QStringLiteral("Count from 1 to 24 separated by spaces."));
				int tokenCount = 0;
				const auto t0 = std::chrono::steady_clock::now();
				const auto generated = LlamaEngine::instance().generate(
					prompt,
					[&](QString piece) -> bool {
						if (!piece.isEmpty()) {
							++tokenCount;
						}
						return !destroyed->load(std::memory_order_acquire);
					},
					48);
				const auto t1 = std::chrono::steady_clock::now();
				const auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
					t1 - t0).count();
				if (tokenCount == 0 && !generated.trimmed().isEmpty()) {
					tokenCount = (std::max)(
						1,
						static_cast<int>(generated.simplified().split(QLatin1Char(' ')).size()));
				}
				const double tokPerSec = (elapsedMs > 0)
					? (static_cast<double>(tokenCount) * 1000.0
						/ static_cast<double>(elapsedMs))
					: 0.0;
				const auto modelName = QFileInfo(modelPath).fileName();

				crl::on_main(boxWeak, [
						boxWeak,
						benchBtn,
						state,
						destroyed,
						refreshRows,
						tokenCount,
						elapsedMs,
						tokPerSec,
						modelName] {
					if (!boxWeak.get() || destroyed->load(std::memory_order_acquire)) {
						return;
					}
					state->benchmarkRunning = false;
					benchBtn->setDisabled(false);
					state->benchmarkStatus = Spark::Tr(
						"Speed: %1 tok/s (%2 tokens in %3 ms) · %4",
						"Скорость: %1 токен/с (%2 токенов за %3 мс) · %4",
						"Geschwindigkeit: %1 Tok/s (%2 Token in %3 ms) · %4")
						.arg(QString::number(tokPerSec, 'f', 1))
						.arg(tokenCount)
						.arg(elapsedMs)
						.arg(modelName);
					refreshRows();
				});
			});
		});

		::Ui::AddSkip(layout);
		::Ui::AddDivider(layout);
		::Ui::AddSkip(layout);
		::Ui::AddSubsectionTitle(
			layout,
			Spark::TrValue(
				"Curated Offline Models",
				"Доступные офлайн-модели",
				"Verfügbare Offline-Modelle"));

		const auto activateModelPath = [=](
				HubModelKind kind,
				const QString &path,
				const QString &displayName) {
			if (kind == HubModelKind::Llm) {
				SparkSettings::setLlmModelPath(path);
			} else {
				SparkSettings::setWhisperModelPath(path);
			}
			refreshRows();
			const auto destroyed = state->destroyed;
			crl::async([boxWeak = base::make_weak(box.get()), destroyed, refreshRows, kind, path, displayName] {
				if (destroyed->load(std::memory_order_acquire)) {
					return;
				}
				bool ok = false;
				if (kind == HubModelKind::Llm) {
					LlamaEngine::instance().unload();
					ok = LlamaEngine::instance().loadModel(path);
				} else {
					WhisperEngine::instance().unload();
					ok = WhisperEngine::instance().loadModel(path);
				}
				crl::on_main(boxWeak, [boxWeak, destroyed, refreshRows, ok, displayName] {
					const auto strongBox = boxWeak.get();
					if (!strongBox || destroyed->load(std::memory_order_acquire)) {
						return;
					}
					refreshRows();
					strongBox->showToast(ok
						? Spark::Tr(
							"Activated model: %1",
							"Активирована модель: %1",
							"Modell aktiviert: %1").arg(displayName)
						: Spark::Tr(
							"Saved model path: %1",
							"Путь к модели сохранён: %1",
							"Modellpfad gespeichert: %1").arg(displayName));
				});
			});
		};

		const auto profiles = BuildModelProfiles();
		for (const auto &prof : profiles) {
			auto rowPtr = std::make_unique<ProfileWidgets>();
			rowPtr->profile = prof;
			auto *row = rowPtr.get();
			state->rows.push_back(std::move(rowPtr));

			const auto titleLabel = box->addRow(
				object_ptr<::Ui::FlatLabel>(
					box,
					rpl::single(prof.displayName),
					st::settingsExperimentalTitle),
				st::settingsExperimentalTitlePadding);
			titleLabel->setSelectable(true);

			const auto statusLabel = box->addRow(
				object_ptr<::Ui::FlatLabel>(
					box,
					row->statusText.value(),
					st::boxDividerLabel),
				st::boxRowPadding);
			statusLabel->setSelectable(true);

			if (prof.isDefault) {
				const auto useDefBtn = ::Settings::AddButtonWithIcon(
					layout,
					Spark::TrValue(
						"Use Default (Packaged Qwen2.5-0.5B)",
						"По умолчанию (встроенная Qwen2.5-0.5B)",
						"Standard verwenden (integriertes Qwen2.5-0.5B)"),
					st::settingsButton,
					{ &st::menuIconRestore });
				useDefBtn->setClickedCallback([=] {
					const auto defPath = SparkSettings::defaultLlmModelPath();
					activateModelPath(HubModelKind::Llm, defPath, row->profile.displayName);
				});
			} else {
				// Download button wrap
				auto dlInner = object_ptr<::Ui::VerticalLayout>(layout);
				auto dlBtn = ::Settings::AddButtonWithIcon(
					dlInner.data(),
					Spark::TrValue(
						"Download Model",
						"Скачать модель",
						"Modell herunterladen"),
					st::settingsButton,
					{ &st::menuIconDownload });
				row->downloadWrap = layout->add(
					object_ptr<::Ui::SlideWrap<::Ui::VerticalLayout>>(
						layout,
						std::move(dlInner)));

				// Cancel button wrap
				auto cancelInner = object_ptr<::Ui::VerticalLayout>(layout);
				auto cancelBtn = ::Settings::AddButtonWithIcon(
					cancelInner.data(),
					Spark::TrValue(
						"Cancel Download",
						"Отменить загрузку",
						"Download abbrechen"),
					st::settingsButtonLight,
					{ &st::menuIconCancel });
				row->cancelWrap = layout->add(
					object_ptr<::Ui::SlideWrap<::Ui::VerticalLayout>>(
						layout,
						std::move(cancelInner)));

				// Activate button wrap
				auto actInner = object_ptr<::Ui::VerticalLayout>(layout);
				auto actBtn = ::Settings::AddButtonWithIcon(
					actInner.data(),
					Spark::TrValue(
						"Activate Model",
						"Активировать модель",
						"Modell aktivieren"),
					st::settingsButton,
					{ &st::menuIconMarkRead });
				row->activateWrap = layout->add(
					object_ptr<::Ui::SlideWrap<::Ui::VerticalLayout>>(
						layout,
						std::move(actInner)));

				// Delete button wrap
				auto delInner = object_ptr<::Ui::VerticalLayout>(layout);
				auto delBtn = ::Settings::AddButtonWithIcon(
					delInner.data(),
					Spark::TrValue(
						"Delete Downloaded Model",
						"Удалить скачанную модель",
						"Heruntergeladenes Modell löschen"),
					st::settingsButtonLight,
					{ &st::menuIconDelete });
				row->deleteWrap = layout->add(
					object_ptr<::Ui::SlideWrap<::Ui::VerticalLayout>>(
						layout,
						std::move(delInner)));
				delBtn->setClickedCallback([boxWeak = base::make_weak(box.get()), row, refreshRows] {
					const auto path = ResolveExistingProfilePath(row->profile.fileName);
					const auto packagedPath = PackagedModelsDir() + QLatin1Char('/') + row->profile.fileName;
					if (path.isEmpty() || PathsReferToSameFile(path, packagedPath)) {
						return;
					}
					const qint64 bytes = QFileInfo(path).size();
					if (row->profile.kind == HubModelKind::Llm
						&& PathsReferToSameFile(path, SparkSettings::llmModelPath())) {
						LlamaEngine::instance().unload();
						SparkSettings::setLlmModelPath(SparkSettings::defaultLlmModelPath());
					} else if (row->profile.kind == HubModelKind::Whisper
						&& PathsReferToSameFile(path, SparkSettings::whisperModelPath())) {
						WhisperEngine::instance().unload();
						SparkSettings::setWhisperModelPath(SparkSettings::defaultWhisperModelPath());
					}
					const bool removed = QFile::remove(path);
					refreshRows();
					if (const auto b = boxWeak.get()) {
						if (removed) {
							const double mb = static_cast<double>(bytes) / (1024.0 * 1024.0);
							b->showToast(Spark::Tr(
								"Deleted %1 (%2 MB freed).",
								"Удалена модель %1 (освобождено %2 МБ).",
								"%1 gelöscht (%2 MB freigegeben).")
								.arg(row->profile.displayName)
								.arg(QString::number(mb, 'f', 1)));
						} else {
							b->showToast(Spark::Tr(
								"Could not delete model file (still in use).",
								"Не удалось удалить файл модели (занят).",
								"Modelldatei konnte nicht gelöscht werden."));
						}
					}
				});

				dlBtn->setClickedCallback([box, boxWeak = base::make_weak(box.get()), state, row, refreshRows] {
					if (row->downloading || state->destroyed->load(std::memory_order_acquire)) {
						return;
					}
					const auto targetDir = WritableModelsDir();
					row->targetPath = targetDir + QLatin1Char('/') + row->profile.fileName;
					row->partPath = row->targetPath + QStringLiteral(".part");
					QFile::remove(row->partPath);

					auto file = std::make_shared<QFile>(row->partPath);
					if (!file->open(QIODevice::WriteOnly | QIODevice::Truncate)) {
						if (const auto b = boxWeak.get()) {
							b->showToast(Spark::Tr(
								"Failed to open destination file for writing.",
								"Не удалось открыть файл для записи.",
								"Zieldatei konnte nicht zum Schreiben geöffnet werden."));
						}
						return;
					}

					row->partFile = file;
					row->downloading = true;
					row->cancelRequested = false;
					row->bytesReceived = 0;
					row->bytesTotal = 0;

					QNetworkRequest request(QUrl(row->profile.url));
					request.setAttribute(
						QNetworkRequest::RedirectPolicyAttribute,
						QNetworkRequest::NoLessSafeRedirectPolicy);
					request.setHeader(
						QNetworkRequest::UserAgentHeader,
						QStringLiteral("SparkDesktop/2.0"));

					QNetworkReply *reply = state->network.get(request);
					row->activeReply = reply;
					refreshRows();

					QObject::connect(reply, &QNetworkReply::readyRead, box, [state, row, reply] {
						if (state->destroyed->load(std::memory_order_acquire)
							|| row->cancelRequested
							|| !row->partFile) {
							return;
						}
						const int httpStatus = reply->attribute(
							QNetworkRequest::HttpStatusCodeAttribute).toInt();
						if (httpStatus >= 300) {
							return;
						}
						const QByteArray chunk = reply->readAll();
						if (!chunk.isEmpty()) {
							row->partFile->write(chunk);
						}
					});

					QObject::connect(
						reply,
						&QNetworkReply::downloadProgress,
						box,
						[state, row, refreshRows](qint64 received, qint64 total) {
							if (state->destroyed->load(std::memory_order_acquire)
								|| row->cancelRequested) {
								return;
							}
							row->bytesReceived = received;
							row->bytesTotal = total;
							refreshRows();
						});

					QObject::connect(
						reply,
						&QNetworkReply::finished,
						box,
						[boxWeak, state, row, reply, refreshRows] {
							if (state->destroyed->load(std::memory_order_acquire)) {
								reply->deleteLater();
								return;
							}
							const auto netErr = reply->error();
							const auto errStr = reply->errorString();
							const int httpStatus = reply->attribute(
								QNetworkRequest::HttpStatusCodeAttribute).toInt();

							if (row->partFile) {
								if (netErr == QNetworkReply::NoError && httpStatus == 200) {
									const QByteArray tail = reply->readAll();
									if (!tail.isEmpty()) {
										row->partFile->write(tail);
									}
								}
								row->partFile->flush();
								row->partFile->close();
								row->partFile.reset();
							}

							row->downloading = false;
							row->activeReply = nullptr;
							reply->deleteLater();

							const bool ok = !row->cancelRequested
								&& netErr == QNetworkReply::NoError
								&& httpStatus == 200
								&& QFileInfo(row->partPath).size() > 0;

							if (ok) {
								if (QFile::exists(row->targetPath)) {
									QFile::remove(row->targetPath);
								}
								if (!QFile::rename(row->partPath, row->targetPath)) {
									QFile::remove(row->partPath);
									if (const auto b = boxWeak.get()) {
										b->showToast(Spark::Tr(
											"Download finished but failed to save model file.",
											"Загрузка завершена, но не удалось сохранить файл модели.",
											"Download abgeschlossen, aber Modelldatei konnte nicht gespeichert werden."));
									}
								} else if (const auto b = boxWeak.get()) {
									b->showToast(Spark::Tr(
										"Downloaded %1 successfully.",
										"Модель %1 успешно скачана.",
										"%1 erfolgreich heruntergeladen.")
										.arg(row->profile.displayName));
								}
							} else {
								QFile::remove(row->partPath);
								if (!row->cancelRequested) {
									if (const auto b = boxWeak.get()) {
										b->showToast(Spark::Tr(
											"Download failed (HTTP %1): %2",
											"Ошибка загрузки (HTTP %1): %2",
											"Download fehlgeschlagen (HTTP %1): %2")
											.arg(httpStatus)
											.arg(errStr));
									}
								}
							}
							refreshRows();
						});
				});

				cancelBtn->setClickedCallback([row, refreshRows] {
					if (!row->downloading) {
						return;
					}
					row->cancelRequested = true;
					if (row->activeReply) {
						row->activeReply->abort();
					}
					refreshRows();
				});

				actBtn->setClickedCallback([row, activateModelPath] {
					const auto path = ResolveExistingProfilePath(row->profile.fileName);
					if (!path.isEmpty()) {
						activateModelPath(row->profile.kind, path, row->profile.displayName);
					}
				});
			}

			::Ui::AddSkip(layout);
		}

		refreshRows();

		box->addButton(
			Spark::TrValue("Close", "Закрыть", "Schließen"),
			[=] {
				box->closeBox();
			});
	});

	ShowSparkBox(controller, fallbackParent, std::move(box));
}

// #9 Morning Briefing Cross-Chat Unread Digest
void ShowMorningBriefingBox(Window::SessionController *controller) {
	if (!controller || SparkSettings::streamerMode()) {
		return;
	}

	const auto weakController = base::make_weak(controller);
	auto box = Box([=](not_null<::Ui::GenericBox*> box) {
		struct BriefingChatRef {
			PeerId peerId = 0;
			QString chatTitle;
			int unreadMessages = 0;
		};
		struct BriefingState {
			bool skipMuted = true;
			bool includeArchived = false;
			QString currentText;
			std::vector<BriefingChatRef> chats;
			std::shared_ptr<std::atomic<bool>> cancelToken;
			~BriefingState() {
				if (cancelToken) {
					cancelToken->store(true, std::memory_order_release);
				}
			}
		};
		const auto state = box->lifetime().make_state<BriefingState>();

		box->setTitle(Spark::TrValue(
			"Morning Briefing · Unread Digest",
			"Утренний дайджест · Непрочитанные",
			"Morgen-Briefing · Ungelesene"));
		box->setWidth(st::boxWideWidth);

		const auto layout = box->verticalLayout();

		const auto skipMutedToggle = ::Settings::AddButtonWithIcon(
			layout,
			Spark::TrValue(
				"Skip Muted Chats",
				"Пропускать заглушённые чаты",
				"Stummgeschaltete Chats überspringen"),
			st::settingsButtonNoIcon);
		skipMutedToggle->toggleOn(rpl::single(state->skipMuted));

		const auto archivedToggle = ::Settings::AddButtonWithIcon(
			layout,
			Spark::TrValue(
				"Include Archived Chats",
				"Включать архивированные чаты",
				"Archivierte Chats einbeziehen"),
			st::settingsButtonNoIcon);
		archivedToggle->toggleOn(rpl::single(state->includeArchived));

		::Ui::AddSkip(layout);

		const auto statsLabel = box->addRow(
			object_ptr<::Ui::FlatLabel>(
				box,
				Spark::TrValue(
					"Scanning unread chats…",
					"Сканирование непрочитанных чатов…",
					"Ungelesene Chats werden durchsucht…"),
				st::boxDividerLabel),
			st::boxRowPadding);

		const auto outputField = box->addRow(
			object_ptr<::Ui::InputField>(
				box,
				st::defaultInputField,
				::Ui::InputField::Mode::MultiLine,
				Spark::TrValue(
					"Building unread briefing…",
					"Формирование утреннего дайджеста…",
					"Morgen-Briefing wird erstellt…"),
				QString()),
			st::boxRowPadding);
		outputField->rawTextEdit()->setReadOnly(true);
		outputField->setMinHeight(200);
		outputField->setMaxHeight(340);

		::Ui::AddSkip(layout);
		const auto jumpWrap = layout->add(
			object_ptr<::Ui::SlideWrap<::Ui::VerticalLayout>>(
				layout,
				object_ptr<::Ui::VerticalLayout>(layout)));
		jumpWrap->toggle(false, anim::type::instant);

		const auto rebuildJumpList = [boxWeak = base::make_weak(box.get()), weakController, state, jumpWrap] {
			const auto inner = jumpWrap->entity();
			while (inner->count() > 0) {
				delete inner->widgetAt(0);
			}
			if (state->chats.empty()) {
				jumpWrap->toggle(false, anim::type::instant);
				return;
			}
			::Ui::AddSubsectionTitle(
				inner,
				Spark::TrValue(
					"Jump to Unread Chats",
					"Перейти к непрочитанным чатам",
					"Zu ungelesenen Chats springen"));
			const int maxButtons = (std::min)(int(state->chats.size()), 10);
			for (int i = 0; i < maxButtons; ++i) {
				const auto ref = state->chats[static_cast<std::size_t>(i)];
				const auto label = QStringLiteral("%1 (%2)")
					.arg(ref.chatTitle)
					.arg(ref.unreadMessages);
				const auto btn = ::Settings::AddButtonWithIcon(
					inner,
					rpl::single(label),
					st::settingsButton,
					{ &st::menuIconChats });
				btn->setClickedCallback([boxWeak, weakController, pid = ref.peerId] {
					if (const auto ctrl = weakController.get()) {
						if (const auto peer = ctrl->session().data().peerLoaded(::PeerId(uint64(pid)))) {
							ctrl->showPeerHistory(peer);
							if (const auto b = boxWeak.get()) {
								b->closeBox();
							}
						}
					}
				});
			}
			const auto markReadBtn = ::Settings::AddButtonWithIcon(
				inner,
				Spark::TrValue(
					"Mark Briefing Chats as Read",
					"Отметить чаты дайджеста прочитанными",
					"Briefing-Chats als gelesen markieren"),
				st::settingsButton,
				{ &st::menuIconMarkRead });
			markReadBtn->setClickedCallback([boxWeak, weakController, state] {
				const auto ctrl = weakController.get();
				if (!ctrl) {
					return;
				}
				int marked = 0;
				for (const auto &ref : state->chats) {
					if (const auto peer = ctrl->session().data().peerLoaded(::PeerId(uint64(ref.peerId)))) {
						if (const auto history = ctrl->session().data().historyLoaded(peer)) {
							MarkAsReadMenu::MarkAsReadThread(history);
							++marked;
						}
					}
				}
				if (const auto b = boxWeak.get()) {
					b->showToast(Spark::Tr(
						"Marked %1 chats as read.",
						"Отмечено прочитанными чатов: %1.",
						"%1 Chats als gelesen markiert.").arg(marked));
				}
			});
			jumpWrap->toggle(true, anim::type::instant);
			if (const auto b = boxWeak.get()) {
				if (b->width() > 0) {
					inner->resizeToWidth(b->width());
				}
			}
		};

		const auto runDigest = std::make_shared<Fn<void()>>();
		*runDigest = [boxWeak = base::make_weak(box.get()), weakController, state, statsLabel, outputField, rebuildJumpList] {
			const auto strongBox = boxWeak.get();
			const auto ctrl = weakController.get();
			if (!strongBox || !ctrl || SparkSettings::streamerMode()) {
				return;
			}
			if (state->cancelToken) {
				state->cancelToken->store(true, std::memory_order_release);
			}
			auto cancelToken = std::make_shared<std::atomic<bool>>(false);
			state->cancelToken = cancelToken;

			const auto collected = CollectUnreadFromSession(
				&ctrl->session(),
				state->skipMuted,
				state->includeArchived);

			state->chats.clear();
			std::map<PeerId, std::size_t> chatMap;
			for (const auto &it : collected.items) {
				const auto f = chatMap.find(it.peerId);
				if (f == chatMap.end()) {
					chatMap.emplace(it.peerId, state->chats.size());
					state->chats.push_back(BriefingChatRef{
						.peerId = it.peerId,
						.chatTitle = it.chatTitle,
						.unreadMessages = 1,
					});
				} else {
					state->chats[f->second].unreadMessages++;
				}
			}
			rebuildJumpList();

			if (collected.items.isEmpty()) {
				strongBox->showLoading(false);
				statsLabel->setText(Spark::Tr(
					"0 unread messages across 0 chats · 0 duplicate reposts merged",
					"0 непрочитанных сообщений в 0 чатах · 0 дублей объединено",
					"0 ungelesene Nachrichten in 0 Chats · 0 Duplikate zusammengeführt"));
				const auto emptyMsg = Spark::Tr(
					"You're all caught up! No unread text messages matched your current filters.",
					"Всё прочитано! Непрочитанных текстовых сообщений с выбранными фильтрами нет.",
					"Alles gelesen! Keine ungelesenen Textnachrichten für die gewählten Filter.");
				state->currentText = emptyMsg;
				outputField->setText(emptyMsg);
				return;
			}

			strongBox->showLoading(true);
			statsLabel->setText(Spark::Tr(
				"Deduplicating %1 unread messages across %2 chats…",
				"Дедупликация %1 непрочитанных сообщений из %2 чатов…",
				"%1 ungelesene Nachrichten aus %2 Chats werden dedupliziert…")
				.arg(collected.items.size())
				.arg(collected.unreadChatCount));
			outputField->clear();

			const auto llmModelPath = SparkSettings::llmModelPath();
			const auto embModelPath = SparkSettings::embeddingModelPath();
			const bool semanticEnabled = SparkSettings::semanticSearchEnabled();

			crl::async([
					boxWeak,
					state,
					cancelToken,
					statsLabel,
					outputField,
					collected,
					llmModelPath,
					embModelPath,
					semanticEnabled] {
				if (cancelToken->load(std::memory_order_acquire)) {
					return;
				}

				QStringList textsForEmbed;
				textsForEmbed.reserve(collected.items.size());
				for (const auto &it : collected.items) {
					textsForEmbed.push_back(QStringLiteral("passage: ") + it.text);
				}

				QVector<Embedding> embeddings;
				if (semanticEnabled
					&& (EmbeddingEngine::instance().ready()
						|| (!embModelPath.isEmpty() && QFileInfo::exists(embModelPath)))) {
					if (EmbeddingEngine::instance().loadModel(embModelPath)) {
						embeddings = EmbeddingEngine::instance().embedBatch(textsForEmbed);
					}
				}

				std::vector<DedupedBriefingItem> kept;
				kept.reserve(static_cast<std::size_t>(collected.items.size()));
				int mergedDuplicates = 0;

				for (int i = 0; i < collected.items.size(); ++i) {
					if (cancelToken->load(std::memory_order_acquire)) {
						return;
					}
					const auto &rawItem = collected.items[i];
					const QString norm = NormalizeDigestText(rawItem.text);
					auto shingles = BuildWordShingles(norm);
					const Embedding emb = (i < embeddings.size())
						? embeddings[i]
						: Embedding();
					const bool hasEmb = IsNonZeroEmbedding(emb);

					int matchedIdx = -1;
					const bool allowFuzzy = norm.size() >= 24 && shingles.size() >= 3;
					for (int k = 0; k < static_cast<int>(kept.size()); ++k) {
						const auto &cand = kept[static_cast<std::size_t>(k)];
						if (!norm.isEmpty() && norm == cand.normalized) {
							matchedIdx = k;
							break;
						}
						if (!allowFuzzy) {
							continue;
						}
						if (hasEmb && IsNonZeroEmbedding(cand.embedding)) {
							if (EmbeddingCosine(emb, cand.embedding) > 0.88F) {
								matchedIdx = k;
								break;
							}
						}
						if (ShingleJaccard(shingles, cand.shingles) > 0.65) {
							matchedIdx = k;
							break;
						}
					}

					if (matchedIdx >= 0) {
						++mergedDuplicates;
						auto &target = kept[static_cast<std::size_t>(matchedIdx)];
						if (rawItem.chatTitle != target.item.chatTitle
							&& !target.alsoInChats.contains(rawItem.chatTitle)) {
							target.alsoInChats.push_back(rawItem.chatTitle);
						}
					} else {
						kept.push_back(DedupedBriefingItem{
							.item = rawItem,
							.normalized = norm,
							.shingles = std::move(shingles),
							.embedding = emb,
							.alsoInChats = {},
						});
					}
				}

				const int totalCount = collected.items.size();
				const int chatCount = collected.unreadChatCount;
				crl::on_main(boxWeak, [
						boxWeak,
						cancelToken,
						statsLabel,
						totalCount,
						chatCount,
						mergedDuplicates] {
					if (!boxWeak.get() || cancelToken->load(std::memory_order_acquire)) {
						return;
					}
					statsLabel->setText(Spark::Tr(
						"%1 unread messages across %2 chats · %3 duplicate reposts merged",
						"%1 непрочитанных сообщений в %2 чатах · %3 дублей объединено",
						"%1 ungelesene Nachrichten in %2 Chats · %3 Duplikate zusammengeführt")
						.arg(totalCount)
						.arg(chatCount)
						.arg(mergedDuplicates));
				});

				const QString fallback = BuildFallbackDigestMarkdown(kept);
				QString aiOutput;
				if (!cancelToken->load(std::memory_order_acquire)
					&& !llmModelPath.isEmpty()
					&& QFileInfo::exists(llmModelPath)
					&& LlamaEngine::instance().loadModel(llmModelPath)) {
					const QString prompt = BuildBriefingPrompt(
						kept,
						totalCount,
						chatCount,
						mergedDuplicates);
					auto streamed = std::make_shared<QString>();
					aiOutput = LlamaEngine::instance().generate(
						prompt,
						[boxWeak, state, cancelToken, outputField, streamed](QString piece) -> bool {
							if (cancelToken->load(std::memory_order_acquire)) {
								return false;
							}
							if (!piece.isEmpty()) {
								streamed->append(piece);
								const QString snapshot = streamed->trimmed();
								crl::on_main(boxWeak, [
										boxWeak,
										state,
										cancelToken,
										outputField,
										snapshot] {
									if (!boxWeak.get()
										|| cancelToken->load(std::memory_order_acquire)
										|| snapshot.isEmpty()) {
										return;
									}
									state->currentText = snapshot;
									outputField->setText(snapshot);
								});
							}
							return !cancelToken->load(std::memory_order_acquire);
						},
						512).trimmed();
				}

				const QString finalText = aiOutput.isEmpty() ? fallback : aiOutput;
				crl::on_main(boxWeak, [
						boxWeak,
						state,
						cancelToken,
						outputField,
						finalText] {
					const auto strong = boxWeak.get();
					if (!strong || cancelToken->load(std::memory_order_acquire)) {
						return;
					}
					strong->showLoading(false);
					state->currentText = finalText;
					outputField->setText(finalText);
				});
			});
		};

		skipMutedToggle->toggledChanges(
		) | rpl::on_next([state, runDigest](bool checked) {
			state->skipMuted = checked;
			(*runDigest)();
		}, skipMutedToggle->lifetime());

		archivedToggle->toggledChanges(
		) | rpl::on_next([state, runDigest](bool checked) {
			state->includeArchived = checked;
			(*runDigest)();
		}, archivedToggle->lifetime());

		box->addLeftButton(
			Spark::TrValue(
				"Copy Briefing",
				"Копировать дайджест",
				"Briefing kopieren"),
			[box, state] {
				const auto toCopy = state->currentText.trimmed();
				if (toCopy.isEmpty()) {
					box->showToast(Spark::Tr(
						"Briefing is empty.",
						"Дайджест пуст.",
						"Briefing ist leer."));
					return;
				}
				QGuiApplication::clipboard()->setText(toCopy);
				box->showToast(Spark::Tr(
					"Morning Briefing copied to clipboard.",
					"Утренний дайджест скопирован в буфер обмена.",
					"Morgen-Briefing in die Zwischenablage kopiert."));
			});

		box->addButton(
			Spark::TrValue("Refresh", "Обновить", "Aktualisieren"),
			[runDigest] {
				(*runDigest)();
			});

		box->addButton(
			Spark::TrValue("Close", "Закрыть", "Schließen"),
			[box] {
				box->closeBox();
			});

		(*runDigest)();
	});

	controller->show(std::move(box), ::Ui::LayerOption::KeepOther);
}

} // namespace Spark::Ui
#endif // SPARK_DESKTOP_BUILD
