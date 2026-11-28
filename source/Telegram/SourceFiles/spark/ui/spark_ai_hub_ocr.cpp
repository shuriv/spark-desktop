// Spark Desktop - Offline Windows Image OCR (#7), Morning Briefing Unread Digest (#9),
// and Built-in AI Model Hub & Benchmark (#11).
#include "spark/ui/spark_nextgen_ui.h"

#include "spark/ai/spark_embedding_engine.h"
#include "spark/ai/spark_llama_engine.h"
#include "spark/ai/spark_model_catalog.h"
#include "spark/ai/spark_whisper_engine.h"
#include "spark/core/spark_asset_installer.h"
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
#include "core/file_utilities.h"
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
#include "ui/widgets/checkbox.h"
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
	return ModelCatalog::writableModelsDir();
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

[[nodiscard]] QString HardwareFitBadge(
		const AiModelCatalogEntry &entry,
		const SystemRamInfo &ram) {
	if (!ram.valid || entry.minRamGb <= 0.0) {
		return QString();
	}
	if (ram.hasGpu && entry.minVramGb > 0.0 && ram.gpuVramGb >= entry.minVramGb) {
		return Spark::Tr("GPU Fit ✓", "Подходит для GPU ✓", "GPU passt ✓");
	}
	if (ram.availGb >= entry.minRamGb) {
		return Spark::Tr("Fits RAM ✓", "Хватает ОЗУ ✓", "RAM passt ✓");
	}
	if (ram.totalGb >= entry.minRamGb) {
		return Spark::Tr(
			"Tight (%1 GB free)",
			"Впритык (%1 ГБ своб.)",
			"Knapp (%1 GB frei)").arg(QString::number(ram.availGb, 'f', 1));
	}
	return Spark::Tr(
		"Needs >= %1 GB RAM",
		"Нужно >= %1 ГБ ОЗУ",
		"Benötigt >= %1 GB RAM").arg(QString::number(entry.minRamGb, 'f', 0));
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

// #11 Built-in AI Model Hub & Hardware Speed Benchmark (Expanded On-Demand Catalog)
void ShowAiModelHubBox(
		Window::SessionController *controller,
		QWidget *fallbackParent) {
	auto box = Box([=](not_null<::Ui::GenericBox*> box) {
		enum class HubSection {
			ChatLlm = 0,
			VoiceWhisper = 1,
			SmartSearch = 2,
			CustomGguf = 3,
		};

		struct HubState {
			SystemRamInfo ram = QuerySystemRam();
			QString modelsDir = ModelCatalog::writableModelsDir();
			HubSection activeSection = HubSection::ChatLlm;
			rpl::variable<QString> benchmarkStatus;
			bool benchmarkRunning = false;
			::Ui::VerticalLayout *catalogHost = nullptr;
			std::map<QString, std::pair<QString, QString>> pendingCustomDownloads; // transferId -> {displayName, url}
			std::shared_ptr<std::atomic<bool>> destroyed =
				std::make_shared<std::atomic<bool>>(false);

			~HubState() {
				destroyed->store(true, std::memory_order_release);
			}
		};

		const auto state = box->lifetime().make_state<HubState>();
		state->benchmarkStatus = Spark::Tr(
			"Ready — click above to measure local token generation speed.",
			"Готово — нажмите выше, чтобы измерить локальную скорость генерации токенов.",
			"Bereit — oben klicken, um die lokale Token-Geschwindigkeit zu messen.");

		box->setTitle(Spark::TrValue(
			"AI Model Hub & Catalog",
			"Центр ИИ-моделей",
			"KI-Modell-Hub & Katalog"));
		box->setWidth(style::ConvertScale(480));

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
					"Models folder: %1 (downloads resume safely in background)",
					"Папка моделей: %1 (загрузки продолжаются в фоне при закрытии окна)",
					"Modellordner: %1 (Downloads laufen im Hintergrund weiter)").arg(state->modelsDir)),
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

		::Ui::AddSkip(layout);
		::Ui::AddDivider(layout);
		::Ui::AddSkip(layout);
		::Ui::AddSubsectionTitle(
			layout,
			Spark::TrValue(
				"Model Category",
				"Категория моделей",
				"Modellkategorie"));

		const auto sectionGroup = std::make_shared<::Ui::RadioenumGroup<HubSection>>(
			HubSection::ChatLlm);
		box->addRow(
			object_ptr<::Ui::Radioenum<HubSection>>(
				box,
				sectionGroup,
				HubSection::ChatLlm,
				Spark::Tr(
					"Chat & Summaries (11 LLMs · 0.5B–7B)",
					"Чат и сводки (11 моделей LLM · 0.5B–7B)",
					"Chat & Zusammenfassungen (11 LLMs)"),
				st::defaultCheckbox),
			st::boxRowPadding);
		box->addRow(
			object_ptr<::Ui::Radioenum<HubSection>>(
				box,
				sectionGroup,
				HubSection::VoiceWhisper,
				Spark::Tr(
					"Voice-to-Text (5 Whisper models)",
					"Расшифровка голоса (5 моделей Whisper)",
					"Sprache-zu-Text (5 Whisper-Modelle)"),
				st::defaultCheckbox),
			st::boxRowPadding);
		box->addRow(
			object_ptr<::Ui::Radioenum<HubSection>>(
				box,
				sectionGroup,
				HubSection::SmartSearch,
				Spark::Tr(
					"Smart Search (384-dim ONNX Embeddings)",
					"Умный поиск (384-dim ONNX эмбеддинги)",
					"Smarte Suche (384-Dim ONNX Embeddings)"),
				st::defaultCheckbox),
			st::boxRowPadding);
		box->addRow(
			object_ptr<::Ui::Radioenum<HubSection>>(
				box,
				sectionGroup,
				HubSection::CustomGguf,
				Spark::Tr(
					"Custom GGUF (Local File / HTTPS URL)",
					"Своя GGUF-модель (файл / HTTPS)",
					"Eigenes GGUF (Datei / HTTPS-URL)"),
				st::defaultCheckbox),
			st::boxRowPadding);

		::Ui::AddSkip(layout);
		state->catalogHost = layout->add(object_ptr<::Ui::VerticalLayout>(layout));

		const auto rebuildCatalog = std::make_shared<Fn<void()>>();

		const auto activateModelPath = [boxWeak = base::make_weak(box.get()), state, rebuildCatalog](
				AiModelCategory cat,
				const QString &path,
				const QString &displayName) {
			if (cat == AiModelCategory::Llm) {
				SparkSettings::setLlmModelPath(path);
			} else if (cat == AiModelCategory::Whisper) {
				SparkSettings::setWhisperModelPath(path);
			} else if (cat == AiModelCategory::Embedding) {
				SparkSettings::setEmbeddingModelPath(path);
			}
			(*rebuildCatalog)();
			const auto destroyed = state->destroyed;
			crl::async([boxWeak, destroyed, rebuildCatalog, cat, path, displayName] {
				if (destroyed->load(std::memory_order_acquire)) {
					return;
				}
				bool ok = false;
				if (cat == AiModelCategory::Llm) {
					LlamaEngine::instance().unload();
					ok = LlamaEngine::instance().loadModel(path);
				} else if (cat == AiModelCategory::Whisper) {
					WhisperEngine::instance().unload();
					ok = WhisperEngine::instance().loadModel(path);
				} else if (cat == AiModelCategory::Embedding) {
					EmbeddingEngine::instance().unload();
					ok = EmbeddingEngine::instance().loadModel(path);
				}
				crl::on_main(boxWeak, [boxWeak, destroyed, rebuildCatalog, cat, ok, displayName] {
					const auto strongBox = boxWeak.get();
					if (!strongBox || destroyed->load(std::memory_order_acquire)) {
						return;
					}
					(*rebuildCatalog)();
					if (cat == AiModelCategory::Embedding) {
						strongBox->showToast(Spark::Tr(
							"Activated %1. Note: Switching embedding models requires rebuilding your local search index for consistent vector scores.",
							"Активирована %1. Примечание: при смене модели эмбеддингов рекомендуется переиндексировать локальный поиск.",
							"%1 aktiviert. Hinweis: Nach dem Wechsel des Embedding-Modells bitte Suchindex neu aufbauen.")
							.arg(displayName));
					} else {
						strongBox->showToast(ok
							? Spark::Tr(
								"Activated model: %1",
								"Активирована модель: %1",
								"Modell aktiviert: %1").arg(displayName)
							: Spark::Tr(
								"Saved model path: %1",
								"Путь к модели сохранён: %1",
								"Modellpfad gespeichert: %1").arg(displayName));
					}
				});
			});
		};

		*rebuildCatalog = [box, boxWeak = base::make_weak(box.get()), layout, state, activateModelPath, rebuildCatalog] {
			auto *host = state->catalogHost;
			while (host && host->count() > 0) {
				delete host->widgetAt(0);
			}

			const auto activeLlm = SparkSettings::llmModelPath();
			const auto activeWhisper = SparkSettings::whisperModelPath();
			const auto activeEmb = SparkSettings::embeddingModelPath();
			const bool llmLoaded = LlamaEngine::instance().ready();
			const bool whisperLoaded = WhisperEngine::instance().ready();
			const bool embLoaded = EmbeddingEngine::instance().ready();

			if (state->activeSection == HubSection::CustomGguf) {
				::Ui::AddSubsectionTitle(
					host,
					Spark::TrValue(
						"Add Custom Local or Remote GGUF Model",
						"Добавить свою GGUF-модель (файл или HTTPS)",
						"Eigenes lokales oder HTTPS-GGUF-Modell hinzufügen"));

				const auto importFileBtn = ::Settings::AddButtonWithIcon(
					host,
					Spark::TrValue(
						"Import Local .gguf File from Disk...",
						"Выбрать локальный файл .gguf с диска...",
						"Lokale .gguf-Datei auswählen..."),
					st::settingsButton,
					{ &st::menuIconFile });
				importFileBtn->setClickedCallback([boxWeak, rebuildCatalog] {
					::FileDialog::GetOpenPath(
						Core::App().getFileDialogParent(),
						Spark::Tr("Select GGUF Model", "Выберите модель GGUF", "GGUF-Modell wählen"),
						QStringLiteral("GGUF Models (*.gguf);;All Files (*.*)"),
						[boxWeak, rebuildCatalog](::FileDialog::OpenResult &&res) {
							if (res.paths.isEmpty() || res.paths.front().isEmpty()) {
								return;
							}
							QString err;
							const bool ok = ModelCatalog::importLocalCustomGguf(res.paths.front(), &err);
							if (const auto b = boxWeak.get()) {
								b->showToast(ok
									? Spark::Tr("Imported GGUF model.", "GGUF-модель добавлена.", "GGUF-Modell importiert.")
									: err);
							}
							(*rebuildCatalog)();
						});
				});

				::Ui::AddSkip(host, st::boxLittleSkip);
				const auto urlField = host->add(
					object_ptr<::Ui::InputField>(
						host,
						st::defaultInputField,
						::Ui::InputField::Mode::SingleLine,
						Spark::TrValue(
							"Direct HTTPS URL to .gguf file...",
							"Прямая HTTPS-ссылка на файл .gguf...",
							"Direkte HTTPS-URL zur .gguf-Datei..."),
						QString()),
					st::boxRowPadding);
				const auto downloadUrlBtn = ::Settings::AddButtonWithIcon(
					host,
					Spark::TrValue(
						"Download Custom GGUF via HTTPS (Resumable)",
						"Скачать GGUF по HTTPS (с докачкой)",
						"Eigenes GGUF per HTTPS herunterladen"),
					st::settingsButton,
					{ &st::menuIconDownload });
				downloadUrlBtn->setClickedCallback([boxWeak, state, urlField, rebuildCatalog] {
					const auto url = urlField->getLastText().trimmed();
					QString transferId;
					QString err;
					if (!ModelCatalog::enqueueCustomGgufUrl(url, QString(), &transferId, &err)) {
						if (const auto b = boxWeak.get()) {
							b->showToast(err);
						}
						return;
					}
					const auto name = AssetInstaller::sanitizeFileName(QFileInfo(QUrl(url).path()).fileName());
					state->pendingCustomDownloads[transferId] = { name, url };
					if (const auto b = boxWeak.get()) {
						b->showToast(Spark::Tr(
							"Started downloading %1 in background.",
							"Начата фоновая загрузка %1.",
							"Hintergrund-Download von %1 gestartet.").arg(name));
					}
					(*rebuildCatalog)();
				});

				// Active custom transfers
				for (const auto &[tid, meta] : state->pendingCustomDownloads) {
					const auto ts = AssetInstaller::instance().state(tid);
					if (!ts || (ts->status != AssetTransferStatus::Queued
						&& ts->status != AssetTransferStatus::Downloading
						&& ts->status != AssetTransferStatus::Verifying)) {
						continue;
					}
					const double recMb = static_cast<double>(ts->bytesReceived) / (1024.0 * 1024.0);
					const QString progress = (ts->bytesTotal > 0)
						? QStringLiteral("%1 / %2 MB (%3%)")
							.arg(QString::number(recMb, 'f', 1))
							.arg(QString::number(static_cast<double>(ts->bytesTotal) / (1024.0 * 1024.0), 'f', 1))
							.arg(static_cast<int>((ts->bytesReceived * 100LL) / ts->bytesTotal))
						: QStringLiteral("%1 MB...").arg(QString::number(recMb, 'f', 1));
					const auto cancelBtn = ::Settings::AddButtonWithLabel(
						host,
						rpl::single(meta.first),
						rpl::single(Spark::Tr("Cancel · %1", "Отмена · %1", "Abbrechen · %1").arg(progress)),
						st::settingsButtonLight,
						{ &st::menuIconCancel });
					cancelBtn->setClickedCallback([tid, rebuildCatalog] {
						AssetInstaller::instance().cancel(tid);
						(*rebuildCatalog)();
					});
				}

				::Ui::AddSkip(host);
				const auto customs = ModelCatalog::customGgufEntries();
				if (customs.isEmpty()) {
					host->add(
						object_ptr<::Ui::FlatLabel>(
							host,
							Spark::TrValue(
								"No custom GGUF models registered yet.",
								"Пользовательских GGUF-моделей пока нет.",
								"Noch keine eigenen GGUF-Modelle registriert."),
							st::boxDividerLabel),
						st::boxRowPadding);
				} else {
					for (const auto &c : customs) {
						const bool isActive = PathsReferToSameFile(c.filePath, activeLlm);
						const double mb = static_cast<double>(c.bytes) / (1024.0 * 1024.0);
						const auto sz = (mb >= 1024.0)
							? QStringLiteral("%1 GB").arg(QString::number(mb / 1024.0, 'f', 2))
							: QStringLiteral("%1 MB").arg(QString::number(mb, 'f', 0));
						const auto btn = ::Settings::AddButtonWithLabel(
							host,
							rpl::single(c.displayName),
							rpl::single(isActive
								? Spark::Tr("Active · %1 ✓", "Активна · %1 ✓", "Aktiv · %1 ✓").arg(sz)
								: Spark::Tr("Activate · %1", "Активировать · %1", "Aktivieren · %1").arg(sz)),
							st::settingsButton,
							{ &st::menuIconMarkRead });
						btn->setClickedCallback([c, activateModelPath] {
							activateModelPath(AiModelCategory::Llm, c.filePath, c.displayName);
						});
						const auto remBtn = ::Settings::AddButtonWithIcon(
							host,
							Spark::TrValue(
								"Remove Custom GGUF Entry",
								"Удалить запись GGUF",
								"Eigenen GGUF-Eintrag entfernen"),
							st::settingsButtonLight,
							{ &st::menuIconDelete });
						remBtn->setClickedCallback([boxWeak, c, rebuildCatalog] {
							if (PathsReferToSameFile(c.filePath, SparkSettings::llmModelPath())) {
								LlamaEngine::instance().unload();
								SparkSettings::setLlmModelPath(SparkSettings::defaultLlmModelPath());
							}
							QString err;
							ModelCatalog::removeCustomGguf(c.id, true, &err);
							if (const auto b = boxWeak.get(); b && !err.isEmpty()) {
								b->showToast(err);
							}
							(*rebuildCatalog)();
						});
					}
				}
			} else {
				const AiModelCategory wantCat = (state->activeSection == HubSection::ChatLlm)
					? AiModelCategory::Llm
					: (state->activeSection == HubSection::VoiceWhisper)
					? AiModelCategory::Whisper
					: AiModelCategory::Embedding;

				if (wantCat == AiModelCategory::Embedding) {
					const auto note = host->add(
						object_ptr<::Ui::FlatLabel>(
							host,
							Spark::TrValue(
								"All curated embedding models output strictly 384-dim vectors and download paired ONNX + tokenizer.json bundles. Switching models requires rebuilding the semantic index.",
								"Все модели эмбеддингов строго 384-мерные и скачиваются парой ONNX + tokenizer.json. После смены модели потребуется переиндексация поиска.",
								"Alle Embedding-Modelle liefern strikt 384-Dim-Vektoren (ONNX + tokenizer.json). Nach einem Wechsel muss der Suchindex neu aufgebaut werden."),
							st::boxDividerLabel),
						st::boxRowPadding);
					note->setTextColorOverride(st::windowSubTextFg->c);
					::Ui::AddSkip(host, st::boxLittleSkip);
				}

				const auto tierHeading = [](AiModelTier tier) -> QString {
					switch (tier) {
					case AiModelTier::PackagedDefault:
						return Spark::Tr("Built-in Default", "Встроенная по умолчанию", "Integrierter Standard");
					case AiModelTier::Compact:
						return Spark::Tr("Compact Tier (Fast / Low RAM)", "Компактные (быстрые / мало ОЗУ)", "Kompakt-Stufe (Schnell / wenig RAM)");
					case AiModelTier::Balanced:
						return Spark::Tr("Balanced Tier (Everyday Quality)", "Сбалансированные (качество + скорость)", "Ausgewogene Stufe");
					case AiModelTier::HighQuality:
						return Spark::Tr("High-Quality Tier (7B / Large)", "Максимальное качество (7B / Large)", "Hochleistungs-Stufe");
					default:
						return {};
					}
				};

				AiModelTier lastTier = AiModelTier::Custom;
				for (const auto &entry : ModelCatalog::curatedEntries()) {
					if (entry.category != wantCat) {
						continue;
					}
					if (entry.tier != lastTier) {
						lastTier = entry.tier;
						::Ui::AddSubsectionTitle(host, rpl::single(tierHeading(entry.tier)));
					}

					const auto installedPath = ModelCatalog::resolveInstalledPrimaryPath(entry);
					const bool onDisk = !installedPath.isEmpty();
					const auto &activePath = (entry.category == AiModelCategory::Llm)
						? activeLlm
						: (entry.category == AiModelCategory::Whisper)
						? activeWhisper
						: activeEmb;
					const bool isActive = onDisk && PathsReferToSameFile(installedPath, activePath);
					const bool engineReady = (entry.category == AiModelCategory::Llm)
						? llmLoaded
						: (entry.category == AiModelCategory::Whisper)
						? whisperLoaded
						: embLoaded;

					const auto transferId = ModelCatalog::transferIdFor(entry.id);
					const auto ts = AssetInstaller::instance().state(transferId);
					const bool isDownloading = ts.has_value()
						&& (ts->status == AssetTransferStatus::Queued
							|| ts->status == AssetTransferStatus::Downloading
							|| ts->status == AssetTransferStatus::Verifying);

					QString rightLabel;
					if (isDownloading) {
						if (ts->status == AssetTransferStatus::Verifying) {
							rightLabel = Spark::Tr("Verifying SHA-256...", "Проверка SHA-256...", "Prüfe SHA-256...");
						} else if (ts->bytesTotal > 0) {
							const int pct = static_cast<int>((ts->bytesReceived * 100LL) / ts->bytesTotal);
							rightLabel = Spark::Tr("Cancel · %1%", "Отмена · %1%", "Abbrechen · %1%").arg(pct);
						} else {
							rightLabel = Spark::Tr("Queued...", "В очереди...", "Warteschlange...");
						}
					} else if (isActive) {
						rightLabel = engineReady
							? Spark::Tr("Active & Loaded ✓", "Активна и загружена ✓", "Aktiv & geladen ✓")
							: Spark::Tr("Active ✓", "Активна ✓", "Aktiv ✓");
					} else if (onDisk) {
						rightLabel = Spark::Tr("Installed · Activate", "Скачана · Включить", "Installiert · Aktivieren");
					} else {
						rightLabel = Spark::Tr("Download · %1", "Скачать · %1", "Laden · %1").arg(entry.sizeLabel());
					}

					const auto btn = ::Settings::AddButtonWithLabel(
						host,
						rpl::single(entry.displayName),
						rpl::single(rightLabel),
						st::settingsButton,
						{
							isDownloading
								? &st::menuIconCancel
								: isActive || onDisk
								? &st::menuIconMarkRead
								: &st::menuIconDownload,
						});

					const auto desc = Spark::Tr(
						entry.summaryEn.toUtf8().constData(),
						entry.summaryRu.toUtf8().constData(),
						entry.summaryDe.toUtf8().constData());
					const auto fit = HardwareFitBadge(entry, state->ram);
					QString metaLine = QStringLiteral("%1 · %2").arg(entry.sizeLabel(), desc);
					if (!fit.isEmpty()) {
						metaLine = QStringLiteral("[%1] %2").arg(fit, metaLine);
					}
					if (isDownloading && ts->bytesTotal > 0) {
						metaLine += QStringLiteral(" (%1 / %2 MB)")
							.arg(QString::number(static_cast<double>(ts->bytesReceived) / (1024.0 * 1024.0), 'f', 1))
							.arg(QString::number(static_cast<double>(ts->bytesTotal) / (1024.0 * 1024.0), 'f', 1));
					}
					const auto sub = host->add(
						object_ptr<::Ui::FlatLabel>(host, metaLine, st::boxDividerLabel),
						st::boxRowPadding);
					sub->setTextColorOverride(st::windowSubTextFg->c);

					btn->setClickedCallback([boxWeak, entry, installedPath, onDisk, isDownloading, transferId, activateModelPath, rebuildCatalog] {
						if (isDownloading) {
							AssetInstaller::instance().cancel(transferId);
							(*rebuildCatalog)();
							return;
						}
						if (onDisk) {
							activateModelPath(entry.category, installedPath, entry.displayName);
							return;
						}
						QString err;
						if (!ModelCatalog::enqueueInstall(entry, &err)) {
							if (const auto b = boxWeak.get()) {
								b->showToast(err);
							}
						}
						(*rebuildCatalog)();
					});

					if (onDisk && !entry.isPackagedDefault && !isDownloading) {
						const auto delBtn = ::Settings::AddButtonWithIcon(
							host,
							Spark::TrValue(
								"Delete Downloaded Model",
								"Удалить скачанную модель",
								"Heruntergeladenes Modell löschen"),
							st::settingsButtonLight,
							{ &st::menuIconDelete });
						delBtn->setClickedCallback([boxWeak, entry, installedPath, rebuildCatalog] {
							if (entry.category == AiModelCategory::Llm
								&& PathsReferToSameFile(installedPath, SparkSettings::llmModelPath())) {
								LlamaEngine::instance().unload();
								SparkSettings::setLlmModelPath(SparkSettings::defaultLlmModelPath());
							} else if (entry.category == AiModelCategory::Whisper
								&& PathsReferToSameFile(installedPath, SparkSettings::whisperModelPath())) {
								WhisperEngine::instance().unload();
								SparkSettings::setWhisperModelPath(SparkSettings::defaultWhisperModelPath());
							} else if (entry.category == AiModelCategory::Embedding
								&& PathsReferToSameFile(installedPath, SparkSettings::embeddingModelPath())) {
								EmbeddingEngine::instance().unload();
								SparkSettings::setEmbeddingModelPath(SparkSettings::defaultEmbeddingModelPath());
							}
							qint64 freed = 0;
							QString err;
							const bool ok = ModelCatalog::deleteInstalled(entry, &freed, &err);
							if (const auto b = boxWeak.get()) {
								b->showToast(ok
									? Spark::Tr(
										"Deleted %1 (%2 MB freed).",
										"Удалена модель %1 (освобождено %2 МБ).",
										"%1 gelöscht (%2 MB freigegeben).")
										.arg(entry.displayName)
										.arg(QString::number(static_cast<double>(freed) / (1024.0 * 1024.0), 'f', 1))
									: err);
							}
							(*rebuildCatalog)();
						});
					}
					::Ui::AddSkip(host, st::boxLittleSkip);
				}
			}

			if (const auto b = boxWeak.get(); b && b->width() > 0) {
				layout->resizeToWidth(b->width());
			}
		};

		benchBtn->setClickedCallback([boxWeak = base::make_weak(box.get()), benchBtn, state, rebuildCatalog] {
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
			crl::async([boxWeak, benchBtn, state, destroyed, rebuildCatalog, modelPath] {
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
						rebuildCatalog,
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
					(*rebuildCatalog)();
				});
			});
		});

		sectionGroup->setChangedCallback([state, rebuildCatalog](HubSection next) {
			state->activeSection = next;
			(*rebuildCatalog)();
		});

		AssetInstaller::instance().stateChanges(
		) | rpl::on_next([boxWeak = base::make_weak(box.get()), state, rebuildCatalog](
				const AssetTransferState &ts) {
			if (!ts.id.startsWith(QStringLiteral("model:"))
				&& !ts.id.startsWith(QStringLiteral("custom-gguf:"))) {
				return;
			}
			if (ts.status == AssetTransferStatus::Completed) {
				if (ts.id.startsWith(QStringLiteral("custom-gguf:"))) {
					const auto it = state->pendingCustomDownloads.find(ts.id);
					if (it != state->pendingCustomDownloads.end()) {
						const auto customTarget = ModelCatalog::writableModelsDir()
							+ QStringLiteral("/custom/") + it->second.first;
						ModelCatalog::registerCompletedCustomGguf(
							it->second.first,
							customTarget,
							it->second.second);
						state->pendingCustomDownloads.erase(it);
					}
				}
				if (const auto b = boxWeak.get()) {
					b->showToast(Spark::Tr(
						"Downloaded & verified %1 (SHA-256 OK).",
						"Модель %1 скачана и проверена (SHA-256 OK).",
						"%1 heruntergeladen & verifiziert (SHA-256 OK).").arg(ts.displayName));
				}
			} else if (ts.status == AssetTransferStatus::Failed) {
				if (const auto b = boxWeak.get()) {
					b->showToast(Spark::Tr(
						"Download failed for %1: %2",
						"Ошибка загрузки %1: %2",
						"Download fehlgeschlagen (%1): %2").arg(ts.displayName, ts.errorMessage));
				}
			}
			(*rebuildCatalog)();
		}, box->lifetime());

		(*rebuildCatalog)();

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
