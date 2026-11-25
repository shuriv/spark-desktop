// Spark Desktop 3.0 - Storage X-Ray (#4), Local Live Dual-Language Mode (#5),
// and Offline Chat Insights Dashboard (#9).
#include "spark/ui/spark_v3_storage_insights.h"

#if defined(SPARK_DESKTOP_BUILD)

#include "spark/ai/spark_llama_engine.h"
#include "spark/spark_i18n.h"
#include "spark/spark_settings.h"
#include "spark/storage/spark_database.h"

#include "base/weak_ptr.h"
#include "core/application.h"
#include "core/file_utilities.h"
#include "data/data_channel.h"
#include "data/data_chat.h"
#include "data/data_document.h"
#include "data/data_download_manager.h"
#include "data/data_media_types.h"
#include "data/data_msg_id.h"
#include "data/data_peer.h"
#include "data/data_photo.h"
#include "data/data_session.h"
#include "data/data_user.h"
#include "history/history.h"
#include "history/history_item.h"
#include "history/view/history_view_element.h"
#include "main/main_session.h"
#include "settings/settings_common.h"
#include "storage/cache/storage_cache_database.h"
#include "ui/layers/generic_box.h"
#include "ui/painter.h"
#include "ui/rp_widget.h"
#include "ui/toast/toast.h"
#include "ui/vertical_list.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/labels.h"
#include "ui/wrap/vertical_layout.h"
#include "window/window_session_controller.h"
#include "styles/style_boxes.h"
#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "styles/style_settings.h"
#include "styles/style_widgets.h"

#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QDirIterator>
#include <QtCore/QFileInfo>
#include <QtCore/QHash>
#include <QtCore/QRegularExpression>
#include <QtCore/QSaveFile>
#include <QtCore/QSet>
#include <QtCore/QSettings>
#include <QtGui/QClipboard>
#include <QtGui/QFont>
#include <QtGui/QFontMetricsF>
#include <QtGui/QGuiApplication>
#include <QtGui/QImage>
#include <QtGui/QLinearGradient>
#include <QtGui/QPainter>
#include <QtGui/QPainterPath>

#include <crl/crl_async.h>
#include <crl/crl_on_main.h>
#include <rpl/rpl.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <utility>
#include <vector>

namespace Spark::Ui {
namespace {

[[nodiscard]] QString FormatSizeHuman(qint64 bytes) {
	if (bytes <= 0) {
		return QStringLiteral("0 B");
	}
	if (bytes < 1024) {
		return QStringLiteral("%1 B").arg(bytes);
	}
	const double kb = double(bytes) / 1024.0;
	if (kb < 1024.0) {
		return QStringLiteral("%1 KB").arg(QString::number(kb, 'f', 1));
	}
	const double mb = kb / 1024.0;
	if (mb < 1024.0) {
		return QStringLiteral("%1 MB").arg(QString::number(mb, 'f', 1));
	}
	return QStringLiteral("%1 GB").arg(QString::number(mb / 1024.0, 'f', 2));
}

[[nodiscard]] qint64 DirectorySizeBytes(const QString &dirPath) {
	qint64 total = 0;
	if (dirPath.isEmpty() || !QFileInfo::exists(dirPath)) {
		return 0;
	}
	QDirIterator it(dirPath, QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
	while (it.hasNext()) {
		it.next();
		total += it.fileInfo().size();
	}
	return total;
}

// ---------------------------------------------------------------------------
// #4 Storage X-Ray data structures & bar widget
// ---------------------------------------------------------------------------
struct PeerStorageStats {
	::PeerId tdPeerId = 0;
	QString title;
	bool isChannel = false;
	bool isGroup = false;
	bool isDm = false;
	qint64 totalBytes = 0;
	qint64 videoBytes = 0;
	qint64 photoBytes = 0;
	qint64 audioBytes = 0;
	qint64 fileBytes = 0;
	int fileCount = 0;
	std::vector<GlobalMsgId> downloadIds;
};

class StorageBreakdownBar final : public ::Ui::RpWidget {
public:
	StorageBreakdownBar(
		QWidget *parent,
		qint64 videos,
		qint64 photos,
		qint64 audio,
		qint64 files)
	: ::Ui::RpWidget(parent)
	, _videos(videos)
	, _photos(photos)
	, _audio(audio)
	, _files(files) {
		setMinimumHeight(42);
		setMaximumHeight(42);
	}

protected:
	void paintEvent(QPaintEvent *) override {
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing, true);
		const qint64 total = std::max<qint64>(1, _videos + _photos + _audio + _files);
		const QRect barRect(0, 2, width(), 14);
		QPainterPath clip;
		clip.addRoundedRect(barRect, 7, 7);
		p.setClipPath(clip);
		p.fillRect(barRect, st::windowBgOver);

		const std::array<std::pair<qint64, QColor>, 4> segs = { {
			{ _videos, QColor(96, 165, 250) },
			{ _photos, QColor(52, 211, 153) },
			{ _audio, QColor(192, 132, 252) },
			{ _files, QColor(251, 191, 36) },
		} };
		double x = 0.0;
		for (const auto &[val, col] : segs) {
			if (val <= 0) continue;
			const double w = (double(val) / double(total)) * double(width());
			p.fillRect(QRectF(x, 2.0, std::max(2.0, w), 14.0), col);
			x += w;
		}
		p.setClipping(false);
		p.setFont(st::normalFont);
		p.setPen(st::windowSubTextFg);
		const auto legend = Spark::Tr(
			"Blue: Videos (%1) · Green: Photos (%2) · Purple: Audio (%3) · Amber: Files (%4)",
			"Синий: Видео (%1) · Зел.: Фото (%2) · Фиол.: Аудио (%3) · Жёлт.: Файлы (%4)",
			"Blau: Videos (%1) · Grün: Fotos (%2) · Lila: Audio (%3) · Gelb: Dateien (%4)")
			.arg(FormatSizeHuman(_videos), FormatSizeHuman(_photos), FormatSizeHuman(_audio), FormatSizeHuman(_files));
		p.drawText(QRect(0, 20, width(), 20), Qt::AlignLeft | Qt::AlignVCenter, legend);
	}

private:
	qint64 _videos = 0;
	qint64 _photos = 0;
	qint64 _audio = 0;
	qint64 _files = 0;
};

// ---------------------------------------------------------------------------
// #5 Local Live Dual-Language Mode state & cache
// ---------------------------------------------------------------------------
struct DualLangStore {
	std::mutex mutex;
	QHash<QString, QString> translationCache; // "acct:peer:msg:lang" -> translated
	rpl::event_stream<PeerId> changed;
};

DualLangStore &DualLang() {
	static DualLangStore s;
	return s;
}

[[nodiscard]] QString DualLangSettingsKey(AccountId acctId, PeerId peerId) {
	return QStringLiteral("Spark/LiveDualLang/%1_%2").arg(acctId).arg(peerId);
}

// ---------------------------------------------------------------------------
// #9 Offline Chat Insights data structures & custom chart renderer
// ---------------------------------------------------------------------------
struct ChatInsightsData {
	QString peerTitle;
	int totalMessages = 0;
	int textMessages = 0;
	int photoMessages = 0;
	int videoMessages = 0;
	int voiceMessages = 0;
	int roundMessages = 0;
	int fileMessages = 0;
	TimeId firstDate = 0;
	TimeId lastDate = 0;
	std::array<int, 24> byHour{};
	std::array<int, 7> byWeekday{}; // 0=Mon..6=Sun
	std::vector<std::pair<QString, int>> topSenders;
	std::vector<std::pair<QString, int>> topWords;
	double avgReplySec = 0.0;
	double medianReplySec = 0.0;
	int replySamples = 0;
};

[[nodiscard]] QString FormatDurationShort(double seconds) {
	if (seconds <= 0.0) {
		return QStringLiteral("—");
	}
	if (seconds < 60.0) {
		return QStringLiteral("%1s").arg(int(std::llround(seconds)));
	}
	const double mins = seconds / 60.0;
	if (mins < 60.0) {
		return QStringLiteral("%1m").arg(QString::number(mins, 'f', 1));
	}
	return QStringLiteral("%1h").arg(QString::number(mins / 60.0, 'f', 1));
}

[[nodiscard]] bool IsStopWord(const QString &w) {
	static const QSet<QString> kStop = {
		QStringLiteral("the"), QStringLiteral("and"), QStringLiteral("for"), QStringLiteral("that"),
		QStringLiteral("this"), QStringLiteral("with"), QStringLiteral("you"), QStringLiteral("are"),
		QStringLiteral("have"), QStringLiteral("from"), QStringLiteral("not"), QStringLiteral("but"),
		QStringLiteral("was"), QStringLiteral("all"), QStringLiteral("can"), QStringLiteral("your"),
		QStringLiteral("just"), QStringLiteral("like"), QStringLiteral("what"), QStringLiteral("about"),
		QStringLiteral("https"), QStringLiteral("http"), QStringLiteral("www"), QStringLiteral("com"),
		QStringLiteral("что"), QStringLiteral("это"), QStringLiteral("как"), QStringLiteral("для"),
		QStringLiteral("или"), QStringLiteral("так"), QStringLiteral("вот"), QStringLiteral("уже"),
		QStringLiteral("если"), QStringLiteral("мне"), QStringLiteral("тебя"), QStringLiteral("меня"),
		QStringLiteral("было"), QStringLiteral("есть"), QStringLiteral("надо"), QStringLiteral("просто"),
		QStringLiteral("тоже"), QStringLiteral("тут"), QStringLiteral("там"), QStringLiteral("они"),
		QStringLiteral("der"), QStringLiteral("die"), QStringLiteral("das"), QStringLiteral("und"),
		QStringLiteral("ist"), QStringLiteral("nicht"), QStringLiteral("mit"), QStringLiteral("für"),
		QStringLiteral("auf"), QStringLiteral("ein"), QStringLiteral("eine"), QStringLiteral("ich"),
	};
	return w.size() < 3 || kStop.contains(w);
}

[[nodiscard]] ChatInsightsData ComputeChatInsights(not_null<History*> history) {
	ChatInsightsData d;
	d.peerTitle = history->peer->name();

	struct MsgBrief {
		TimeId date = 0;
		PeerId senderId = 0;
	};
	std::vector<MsgBrief> timeline;
	QHash<QString, int> senderCounts;
	QHash<QString, int> wordCounts;
	static const QRegularExpression kWordRx(QStringLiteral(R"([\p{L}\p{N}]{3,})"));

	constexpr int kMaxScan = 2500;
	for (auto bIt = history->blocks.rbegin();
			bIt != history->blocks.rend() && d.totalMessages < kMaxScan;
			++bIt) {
		const auto &block = *bIt;
		if (!block) continue;
		for (auto mIt = block->messages.rbegin();
				mIt != block->messages.rend() && d.totalMessages < kMaxScan;
				++mIt) {
			const auto &view = *mIt;
			if (!view) continue;
			HistoryItem *item = view->data();
			if (!item || !item->isRegular() || item->isService() || item->isSparkDeleted()) {
				continue;
			}
			++d.totalMessages;
			const TimeId ts = item->date();
			if (ts > 0) {
				if (d.firstDate == 0 || ts < d.firstDate) d.firstDate = ts;
				if (ts > d.lastDate) d.lastDate = ts;
				const auto dt = QDateTime::fromSecsSinceEpoch(ts).toLocalTime();
				const int hr = std::clamp(dt.time().hour(), 0, 23);
				const int wd = std::clamp(dt.date().dayOfWeek() - 1, 0, 6);
				d.byHour[static_cast<std::size_t>(hr)]++;
				d.byWeekday[static_cast<std::size_t>(wd)]++;
			}
			const auto from = item->from();
			const auto senderName = from ? from->name() : d.peerTitle;
			senderCounts[senderName]++;
			timeline.push_back({ ts, from ? static_cast<PeerId>(from->id.value) : 0 });

			if (const auto media = item->media()) {
				if (media->photo()) {
					++d.photoMessages;
				} else if (const auto doc = media->document()) {
					if (doc->isVoiceMessage()) ++d.voiceMessages;
					else if (doc->isVideoMessage()) ++d.roundMessages;
					else if (doc->isVideoFile() || doc->isAnimation()) ++d.videoMessages;
					else ++d.fileMessages;
				} else {
					++d.textMessages;
				}
			} else {
				++d.textMessages;
			}

			const auto txt = item->originalText().text.toLower();
			if (!txt.isEmpty()) {
				auto it = kWordRx.globalMatch(txt);
				while (it.hasNext()) {
					const auto w = it.next().captured(0);
					if (!IsStopWord(w)) {
						wordCounts[w]++;
					}
				}
			}
		}
	}

	// Reply latency between alternating senders (reverse timeline is newest -> oldest)
	std::sort(timeline.begin(), timeline.end(), [](const MsgBrief &a, const MsgBrief &b) {
		return a.date < b.date;
	});
	std::vector<double> deltas;
	for (std::size_t i = 1; i < timeline.size(); ++i) {
		if (timeline[i].senderId != 0
			&& timeline[i - 1].senderId != 0
			&& timeline[i].senderId != timeline[i - 1].senderId) {
			const qint64 diff = qint64(timeline[i].date) - qint64(timeline[i - 1].date);
			if (diff > 0 && diff <= 6 * 3600) {
				deltas.push_back(double(diff));
			}
		}
	}
	if (!deltas.empty()) {
		double sum = 0.0;
		for (double v : deltas) sum += v;
		d.avgReplySec = sum / double(deltas.size());
		std::sort(deltas.begin(), deltas.end());
		d.medianReplySec = deltas[deltas.size() / 2];
		d.replySamples = int(deltas.size());
	}

	for (auto it = senderCounts.cbegin(); it != senderCounts.cend(); ++it) {
		d.topSenders.emplace_back(it.key(), it.value());
	}
	std::sort(d.topSenders.begin(), d.topSenders.end(), [](const auto &a, const auto &b) {
		return a.second > b.second;
	});
	if (d.topSenders.size() > 8) d.topSenders.resize(8);

	for (auto it = wordCounts.cbegin(); it != wordCounts.cend(); ++it) {
		if (it.value() >= 2) {
			d.topWords.emplace_back(it.key(), it.value());
		}
	}
	std::sort(d.topWords.begin(), d.topWords.end(), [](const auto &a, const auto &b) {
		return a.second > b.second;
	});
	if (d.topWords.size() > 14) d.topWords.resize(14);

	return d;
}

class HourlyBarChartWidget final : public ::Ui::RpWidget {
public:
	HourlyBarChartWidget(QWidget *parent, std::array<int, 24> hours)
	: ::Ui::RpWidget(parent)
	, _hours(hours) {
		setMinimumHeight(112);
		setMaximumHeight(112);
	}

protected:
	void paintEvent(QPaintEvent *) override {
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing, true);
		const QRect bgRect = rect();
		QPainterPath bgPath;
		bgPath.addRoundedRect(bgRect, 10, 10);
		p.fillPath(bgPath, st::windowBgOver);

		int maxVal = 1;
		int peakHour = 0;
		for (int i = 0; i < 24; ++i) {
			if (_hours[static_cast<std::size_t>(i)] > maxVal) {
				maxVal = _hours[static_cast<std::size_t>(i)];
				peakHour = i;
			}
		}

		const int padX = 12;
		const int chartTop = 14;
		const int chartH = height() - 36;
		const double stepW = double(std::max(24, width() - 2 * padX)) / 24.0;
		const double barW = std::max(3.0, stepW - 3.0);

		for (int h = 0; h < 24; ++h) {
			const int val = _hours[static_cast<std::size_t>(h)];
			const double ratio = double(val) / double(maxVal);
			const double bh = std::max(2.0, ratio * double(chartH));
			const double bx = padX + h * stepW + 1.5;
			const double by = chartTop + (chartH - bh);
			QPainterPath bp;
			bp.addRoundedRect(QRectF(bx, by, barW, bh), 2.5, 2.5);
			QColor col = (h == peakHour && val > 0)
				? QColor(96, 165, 250)
				: st::windowActiveTextFg->c;
			if (h != peakHour) col.setAlpha(155);
			p.fillPath(bp, col);
		}

		p.setPen(st::windowSubTextFg);
		p.setFont(st::normalFont);
		for (int h : { 0, 6, 12, 18, 23 }) {
			const int lx = padX + int(h * stepW);
			p.drawText(QRect(lx - 8, height() - 20, 28, 16), Qt::AlignCenter, QStringLiteral("%1h").arg(h, 2, 10, QLatin1Char('0')));
		}
	}

private:
	std::array<int, 24> _hours{};
};

[[nodiscard]] QImage RenderInsightsCardPng(const ChatInsightsData &d) {
	constexpr int W = 680;
	constexpr int H = 480;
	QImage img(W * 2, H * 2, QImage::Format_ARGB32_Premultiplied);
	img.setDevicePixelRatio(2.0);
	QPainter p(&img);
	p.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing);

	QLinearGradient grad(0, 0, W, H);
	grad.setColorAt(0.0, QColor(15, 23, 42));
	grad.setColorAt(0.55, QColor(30, 27, 75));
	grad.setColorAt(1.0, QColor(15, 45, 76));
	p.fillRect(0, 0, W, H, grad);

	QFont titleFont(QGuiApplication::font());
	titleFont.setPointSizeF(15.0);
	titleFont.setWeight(QFont::Bold);
	QFont subFont(QGuiApplication::font());
	subFont.setPointSizeF(9.5);
	QFont bodyFont(QGuiApplication::font());
	bodyFont.setPointSizeF(10.0);

	p.setFont(titleFont);
	p.setPen(QColor(248, 250, 252));
	p.drawText(QRect(28, 22, W - 56, 30), Qt::AlignLeft | Qt::AlignVCenter,
		QStringLiteral("Chat Insights · ") + d.peerTitle);

	p.setFont(subFont);
	p.setPen(QColor(148, 163, 184));
	p.drawText(QRect(28, 52, W - 56, 20), Qt::AlignLeft | Qt::AlignVCenter,
		QStringLiteral("%1 messages analyzed · Avg reply: %2 · Median: %3")
			.arg(d.totalMessages)
			.arg(FormatDurationShort(d.avgReplySec))
			.arg(FormatDurationShort(d.medianReplySec)));

	// Hourly histogram card
	const QRect chartCard(28, 86, W - 56, 136);
	QPainterPath cp;
	cp.addRoundedRect(chartCard, 14, 14);
	p.fillPath(cp, QColor(22, 31, 52, 230));
	p.setPen(QPen(QColor(129, 140, 248, 70), 1));
	p.drawPath(cp);

	int maxH = 1;
	for (int v : d.byHour) maxH = std::max(maxH, v);
	const double step = double(chartCard.width() - 32) / 24.0;
	for (int h = 0; h < 24; ++h) {
		const double bh = std::max(3.0, (double(d.byHour[static_cast<std::size_t>(h)]) / double(maxH)) * 84.0);
		const QRectF bar(chartCard.left() + 16 + h * step, chartCard.bottom() - 26 - bh, std::max(4.0, step - 4.0), bh);
		p.fillRect(bar, QColor(96, 165, 250));
	}
	p.setPen(QColor(148, 163, 184));
	for (int h : { 0, 6, 12, 18, 23 }) {
		p.drawText(QRect(chartCard.left() + 10 + int(h * step), chartCard.bottom() - 22, 28, 18),
			Qt::AlignCenter, QStringLiteral("%1h").arg(h, 2, 10, QLatin1Char('0')));
	}

	// Bottom two columns: Top Senders + Media & Top Words
	const QRect leftCard(28, 238, 304, 204);
	const QRect rightCard(348, 238, 304, 204);
	for (const auto &rc : { leftCard, rightCard }) {
		QPainterPath rp;
		rp.addRoundedRect(rc, 14, 14);
		p.fillPath(rp, QColor(22, 31, 52, 230));
		p.setPen(QPen(QColor(129, 140, 248, 70), 1));
		p.drawPath(rp);
	}

	p.setFont(bodyFont);
	p.setPen(QColor(129, 140, 248));
	p.drawText(QRect(leftCard.left() + 14, leftCard.top() + 12, 276, 22), Qt::AlignLeft, QStringLiteral("Top Senders"));
	p.setPen(QColor(248, 250, 252));
	int sy = leftCard.top() + 40;
	for (int i = 0; i < std::min(6, int(d.topSenders.size())); ++i) {
		const auto &[name, cnt] = d.topSenders[static_cast<std::size_t>(i)];
		const int pct = (d.totalMessages > 0) ? int((cnt * 100) / d.totalMessages) : 0;
		p.drawText(QRect(leftCard.left() + 14, sy, 276, 22), Qt::AlignLeft,
			QStringLiteral("%1. %2 — %3 (%4%)").arg(i + 1).arg(name.left(20)).arg(cnt).arg(pct));
		sy += 24;
	}

	p.setPen(QColor(52, 211, 153));
	p.drawText(QRect(rightCard.left() + 14, rightCard.top() + 12, 276, 22), Qt::AlignLeft, QStringLiteral("Media & Top Keywords"));
	p.setPen(QColor(226, 232, 240));
	p.drawText(QRect(rightCard.left() + 14, rightCard.top() + 40, 276, 54), Qt::TextWordWrap,
		QStringLiteral("Text: %1 · Photos: %2 · Videos: %3\nVoices: %4 · Circles: %5 · Files: %6")
			.arg(d.textMessages).arg(d.photoMessages).arg(d.videoMessages)
			.arg(d.voiceMessages).arg(d.roundMessages).arg(d.fileMessages));

	QStringList topW;
	for (int i = 0; i < std::min(10, int(d.topWords.size())); ++i) {
		topW.push_back(QStringLiteral("%1 (%2)")
			.arg(d.topWords[static_cast<std::size_t>(i)].first)
			.arg(d.topWords[static_cast<std::size_t>(i)].second));
	}
	p.setPen(QColor(148, 163, 184));
	p.drawText(QRect(rightCard.left() + 14, rightCard.top() + 102, 276, 92), Qt::TextWordWrap,
		topW.isEmpty() ? QStringLiteral("—") : topW.join(QStringLiteral(" · ")));

	p.setFont(subFont);
	p.setPen(QColor(148, 163, 184));
	p.drawText(QRect(28, H - 30, W - 56, 20), Qt::AlignRight | Qt::AlignVCenter, QStringLiteral("Spark Desktop 3.0 · Offline Insights"));
	return img;
}

} // namespace

// ---------------------------------------------------------------------------
// #4 Storage X-Ray & Selective Cleanup
// ---------------------------------------------------------------------------
void ShowStorageXrayBox(Window::SessionController *controller) {
	if (!controller || SparkSettings::streamerMode()) {
		return;
	}
	const auto weakCtrl = base::make_weak(controller);

	auto box = Box([=](not_null<::Ui::GenericBox*> box) {
		box->setWidth(st::boxWideWidth);
		box->setTitle(Spark::TrValue(
			"Storage X-Ray & Selective Cleanup",
			"Рентген хранилища и выборочная очистка",
			"Speicher-Röntgen & Gezielte Bereinigung"));

		const auto layout = box->verticalLayout();
		const auto contentWrap = layout->add(object_ptr<::Ui::VerticalLayout>(layout));

		const auto rebuild = std::make_shared<Fn<void()>>();
		*rebuild = [boxWeak = base::make_weak(box.get()), weakCtrl, contentWrap, rebuild] {
			const auto b = boxWeak.get();
			const auto ctrl = weakCtrl.get();
			if (!b || !ctrl) {
				return;
			}
			while (contentWrap->count() > 0) {
				delete contentWrap->widgetAt(0);
			}

			auto &session = ctrl->session();
			auto &dm = Core::App().downloadManager();
			const uint64 sessionUid = session.uniqueId();

			std::map<::PeerId, PeerStorageStats> byPeer;
			qint64 totalDownloads = 0;
			qint64 totalVideos = 0;
			qint64 totalPhotos = 0;
			qint64 totalAudio = 0;
			qint64 totalFiles = 0;

			for (const auto *entry : dm.loadedList()) {
				if (!entry) continue;
				const auto pid = entry->itemId.peer;
				qint64 sz = entry->size;
				if (sz <= 0 && !entry->path.isEmpty() && QFileInfo::exists(entry->path)) {
					sz = QFileInfo(entry->path).size();
				}
				if (sz <= 0) continue;

				auto &st = byPeer[pid];
				if (st.tdPeerId == 0) {
					st.tdPeerId = pid;
					if (const auto peer = session.data().peerLoaded(pid)) {
						st.title = peer->name();
						st.isChannel = peer->isBroadcast();
						st.isGroup = peer->isChat() || peer->isMegagroup();
						st.isDm = peer->isUser();
					} else {
						st.title = QStringLiteral("Chat %1").arg(pid.value);
						st.isChannel = peerIsChannel(pid);
					}
				}
				st.totalBytes += sz;
				st.fileCount++;
				st.downloadIds.push_back(GlobalMsgId{ entry->itemId, sessionUid });
				totalDownloads += sz;

				const auto lower = entry->path.toLower();
				if (entry->download.type == Data::DownloadType::Photo
					|| lower.endsWith(QStringLiteral(".jpg"))
					|| lower.endsWith(QStringLiteral(".jpeg"))
					|| lower.endsWith(QStringLiteral(".png"))
					|| lower.endsWith(QStringLiteral(".webp"))) {
					st.photoBytes += sz;
					totalPhotos += sz;
				} else if (lower.endsWith(QStringLiteral(".mp4"))
					|| lower.endsWith(QStringLiteral(".mov"))
					|| lower.endsWith(QStringLiteral(".mkv"))
					|| lower.endsWith(QStringLiteral(".webm"))) {
					st.videoBytes += sz;
					totalVideos += sz;
				} else if (lower.endsWith(QStringLiteral(".ogg"))
					|| lower.endsWith(QStringLiteral(".mp3"))
					|| lower.endsWith(QStringLiteral(".m4a"))
					|| lower.endsWith(QStringLiteral(".wav"))
					|| lower.endsWith(QStringLiteral(".flac"))) {
					st.audioBytes += sz;
					totalAudio += sz;
				} else {
					st.fileBytes += sz;
					totalFiles += sz;
				}
			}

			const qint64 sparkArchiveBytes = QFileInfo(Database::instance().path()).size();
			const qint64 modelsBytes = DirectorySizeBytes(SparkSettings::appDataDir() + QStringLiteral("/models"));

			contentWrap->add(
				object_ptr<::Ui::FlatLabel>(
					contentWrap,
					rpl::single(Spark::Tr(
						"Tracked Downloads: %1 · AI Models: %2\nAnti-Delete Encrypted Archive: %3 (Protected — never erased by cleanup)",
						"Загрузки чатов: %1 · ИИ-модели: %2\nАрхив анти-удаления: %3 (Защищён — очистка его не трогает)",
						"Downloads: %1 · KI-Modelle: %2\nAnti-Delete-Archiv: %3 (Geschützt — wird nie gelöscht)")
						.arg(FormatSizeHuman(totalDownloads), FormatSizeHuman(modelsBytes), FormatSizeHuman(sparkArchiveBytes))),
					st::boxLabel),
				st::boxRowPadding);

			contentWrap->add(
				object_ptr<StorageBreakdownBar>(
					contentWrap, totalVideos, totalPhotos, totalAudio, totalFiles),
				st::boxRowPadding);

			::Ui::AddSkip(contentWrap);

			// Smart Selective Cleanup Actions
			const auto cleanNonDmBtn = ::Settings::AddButtonWithIcon(
				contentWrap,
				Spark::TrValue(
					"Clean Channels & Groups Downloads (Keep DMs & Anti-Delete)",
					"Очистить загрузки каналов и групп (сохранить ЛС и анти-удаление)",
					"Kanal- & Gruppen-Downloads leeren (DMs & Anti-Delete behalten)"),
				st::settingsButton,
				{ &st::menuIconDelete });
			cleanNonDmBtn->setClickedCallback([boxWeak, byPeer, rebuild] {
				std::vector<GlobalMsgId> ids;
				qint64 freed = 0;
				for (const auto &[pid, st] : byPeer) {
					if (!st.isDm) {
						ids.insert(ids.end(), st.downloadIds.begin(), st.downloadIds.end());
						freed += st.totalBytes;
					}
				}
				if (ids.empty()) {
					if (const auto sb = boxWeak.get()) {
						sb->showToast(Spark::Tr(
							"No channel/group downloads to clean.",
							"Нет загрузок каналов/групп для очистки.",
							"Keine Kanal-/Gruppen-Downloads zu löschen."));
					}
					return;
				}
				Core::App().downloadManager().deleteFiles(ids);
				if (const auto sb = boxWeak.get()) {
					sb->showToast(Spark::Tr(
						"Cleaned %1 files (%2 freed). DMs & Anti-Delete untouched!",
						"Удалено файлов: %1 (освобождено %2). ЛС и анти-удаление сохранены!",
						"%1 Dateien gelöscht (%2 frei). DMs & Anti-Delete erhalten!")
						.arg(ids.size()).arg(FormatSizeHuman(freed)));
				}
				(*rebuild)();
			});

			const auto clearCacheBtn = ::Settings::AddButtonWithIcon(
				contentWrap,
				Spark::TrValue(
					"Clear Telegram Media Cache (Preserves Spark Archive)",
					"Очистить кэш медиа Telegram (архив Spark сохраняется)",
					"Telegram-Medien-Cache leeren (Spark-Archiv bleibt erhalten)"),
				st::settingsButton,
				{ &st::menuIconClear });
			clearCacheBtn->setClickedCallback([boxWeak, weakCtrl] {
				const auto c = weakCtrl.get();
				if (!c) return;
				c->session().data().cache().clear([boxWeak](::Storage::Cache::Error) {});
				c->session().data().cacheBigFile().clear([boxWeak](::Storage::Cache::Error) {
					crl::on_main(boxWeak, [boxWeak] {
						if (const auto sb = boxWeak.get()) {
							sb->showToast(Spark::Tr(
								"Telegram media cache cleared cleanly!",
								"Кэш медиа Telegram очищен!",
								"Telegram-Medien-Cache geleert!"));
						}
					});
				});
			});

			::Ui::AddSkip(contentWrap);
			::Ui::AddDivider(contentWrap);
			::Ui::AddSkip(contentWrap);
			::Ui::AddSubsectionTitle(
				contentWrap,
				Spark::TrValue(
					"Largest Chats by Downloaded Media",
					"Крупнейшие чаты по скачанным медиа",
					"Größte Chats nach heruntergeladenen Medien"));

			std::vector<PeerStorageStats> ranked;
			ranked.reserve(byPeer.size());
			for (auto &[pid, st] : byPeer) {
				ranked.push_back(st);
			}
			std::sort(ranked.begin(), ranked.end(), [](const PeerStorageStats &a, const PeerStorageStats &b) {
				return a.totalBytes > b.totalBytes;
			});

			if (ranked.empty()) {
				contentWrap->add(
					object_ptr<::Ui::FlatLabel>(
						contentWrap,
						Spark::TrValue(
							"No tracked downloaded media files found for this account yet.",
							"Для этого аккаунта пока нет скачанных медиафайлов.",
							"Noch keine heruntergeladenen Mediendateien für dieses Konto."),
						st::boxDividerLabel),
					st::boxRowPadding);
			} else {
				const int take = std::min(20, int(ranked.size()));
				for (int i = 0; i < take; ++i) {
					const auto &st = ranked[static_cast<std::size_t>(i)];
					const QString kindBadge = st.isChannel
						? Spark::Tr("[Channel]", "[Канал]", "[Kanal]")
						: st.isGroup
						? Spark::Tr("[Group]", "[Группа]", "[Gruppe]")
						: Spark::Tr("[DM]", "[ЛС]", "[DM]");
					const auto btn = ::Settings::AddButtonWithIcon(
						contentWrap,
						rpl::single(QStringLiteral("%1 %2 — %3 (%4 files)")
							.arg(kindBadge, st.title, FormatSizeHuman(st.totalBytes))
							.arg(st.fileCount)),
						st::settingsButton,
						{ &st::menuIconDelete });
					const auto ids = st.downloadIds;
					const auto title = st.title;
					const auto bytes = st.totalBytes;
					btn->setClickedCallback([boxWeak, ids, title, bytes, rebuild] {
						Core::App().downloadManager().deleteFiles(ids);
						if (const auto sb = boxWeak.get()) {
							sb->showToast(Spark::Tr(
								"Cleaned %1 (%2 freed).",
								"Очищен чат %1 (освобождено %2).",
								"%1 geleert (%2 frei).").arg(title, FormatSizeHuman(bytes)));
						}
						(*rebuild)();
					});
				}
			}

			if (b->width() > 0) {
				contentWrap->resizeToWidth(b->width());
			}
		};

		(*rebuild)();

		box->addLeftButton(
			Spark::TrValue("Refresh", "Обновить", "Aktualisieren"),
			[rebuild] { (*rebuild)(); });
		box->addButton(
			Spark::TrValue("Close", "Закрыть", "Schließen"),
			[box] { box->closeBox(); });
	});

	controller->show(std::move(box), ::Ui::LayerOption::KeepOther);
}

// ---------------------------------------------------------------------------
// #5 Local Live Dual-Language Mode
// ---------------------------------------------------------------------------
bool IsLiveDualLangEnabled(AccountId accountId, PeerId peerId) {
	if (accountId == 0 || peerId == 0) {
		return false;
	}
	QSettings s;
	return s.value(DualLangSettingsKey(accountId, peerId), false).toBool();
}

void SetLiveDualLangEnabled(AccountId accountId, PeerId peerId, bool enabled) {
	if (accountId == 0 || peerId == 0) {
		return;
	}
	QSettings s;
	if (enabled) {
		s.setValue(DualLangSettingsKey(accountId, peerId), true);
	} else {
		s.remove(DualLangSettingsKey(accountId, peerId));
	}
	DualLang().changed.fire_copy(peerId);
}

void ToggleLiveDualLangForPeer(
		Window::SessionController *controller,
		PeerData *peer) {
	if (!controller || !peer || SparkSettings::streamerMode()) {
		return;
	}
	const auto acctId = static_cast<AccountId>(controller->session().userId().bare);
	const auto peerId = static_cast<PeerId>(peer->id.value);
	const bool next = !IsLiveDualLangEnabled(acctId, peerId);
	SetLiveDualLangEnabled(acctId, peerId, next);
	controller->showToast(next
		? Spark::Tr(
			"Local Live Dual-Language Mode: ON (%1)",
			"Локальный живой двуязычный режим: ВКЛ (%1)",
			"Lokaler Live-Zweisprachenmodus: EIN (%1)").arg(SparkSettings::aiTargetLanguage())
		: Spark::Tr(
			"Local Live Dual-Language Mode: OFF",
			"Локальный живой двуязычный режим: ВЫКЛ",
			"Lokaler Live-Zweisprachenmodus: AUS"));
}

rpl::producer<PeerId> LiveDualLangChanged() {
	return DualLang().changed.events();
}

void RequestLiveDualLangTranslation(
		AccountId accountId,
		PeerId peerId,
		MsgId msgId,
		const QString &sourceText,
		std::function<void(QString)> onTranslated) {
	const auto clean = sourceText.trimmed();
	if (clean.isEmpty() || !onTranslated) {
		return;
	}
	const auto targetLang = SparkSettings::aiTargetLanguage();
	const auto cacheKey = QStringLiteral("%1:%2:%3:%4")
		.arg(accountId).arg(peerId).arg(msgId).arg(targetLang);
	{
		auto &dl = DualLang();
		std::lock_guard<std::mutex> lock(dl.mutex);
		const auto it = dl.translationCache.constFind(cacheKey);
		if (it != dl.translationCache.cend()) {
			onTranslated(it.value());
			return;
		}
	}
	const auto modelPath = SparkSettings::llmModelPath();
	if (modelPath.isEmpty() || !QFileInfo::exists(modelPath)) {
		return;
	}
	crl::async([cacheKey, modelPath, clean, targetLang, onTranslated = std::move(onTranslated)]() mutable {
		if (!LlamaEngine::instance().loadModel(modelPath)) {
			return;
		}
		const auto prompt = LlamaEngine::buildChatPrompt(
			QStringLiteral("Translate the message concisely into %1. Output ONLY the translation.").arg(targetLang),
			clean.left(1000));
		const auto out = LlamaEngine::instance().generate(prompt, {}, 196).trimmed();
		if (out.isEmpty()) {
			return;
		}
		{
			auto &dl = DualLang();
			std::lock_guard<std::mutex> lock(dl.mutex);
			if (dl.translationCache.size() > 500) {
				dl.translationCache.clear();
			}
			dl.translationCache.insert(cacheKey, out);
		}
		crl::on_main([out, onTranslated = std::move(onTranslated)] {
			onTranslated(out);
		});
	});
}

void ShowLiveDualLangPanelBox(
		Window::SessionController *controller,
		PeerData *peer) {
	if (!controller || SparkSettings::streamerMode()) {
		return;
	}
	PeerData *target = peer ? peer : controller->activeChatCurrent().peer();
	if (!target) {
		return;
	}
	const auto acctId = static_cast<AccountId>(controller->session().userId().bare);
	const auto peerId = static_cast<PeerId>(target->id.value);
	const auto history = controller->session().data().historyLoaded(target);
	if (!history) {
		return;
	}

	auto box = Box([=](not_null<::Ui::GenericBox*> box) {
		box->setWidth(st::boxWideWidth);
		box->setTitle(rpl::single(Spark::Tr(
			"Local Dual-Language View · %1",
			"Локальный двуязычный просмотр · %1",
			"Lokale Zweisprachenansicht · %1").arg(target->name())));

		const auto layout = box->verticalLayout();
		const auto toggleBtn = ::Settings::AddButtonWithIcon(
			layout,
			Spark::TrValue(
				"Auto-Translate Incoming Messages in This Chat (Local AI)",
				"Автоперевод входящих в этом чате (локальный ИИ)",
				"Eingehende Nachrichten in diesem Chat lokal übersetzen"),
			st::settingsButtonNoIcon);
		toggleBtn->toggleOn(rpl::single(IsLiveDualLangEnabled(acctId, peerId)));
		toggleBtn->toggledChanges() | rpl::on_next([acctId, peerId](bool on) {
			SetLiveDualLangEnabled(acctId, peerId, on);
		}, toggleBtn->lifetime());

		::Ui::AddDivider(layout);
		::Ui::AddSkip(layout);

		struct BilingualItem {
			MsgId msgId = 0;
			QString sender;
			QString original;
		};
		std::vector<BilingualItem> recent;
		for (auto bIt = history->blocks.rbegin();
				bIt != history->blocks.rend() && int(recent.size()) < 10;
				++bIt) {
			if (!*bIt) continue;
			for (auto mIt = (*bIt)->messages.rbegin();
					mIt != (*bIt)->messages.rend() && int(recent.size()) < 10;
					++mIt) {
				if (!*mIt) continue;
				HistoryItem *it = (*mIt)->data();
				if (!it || !it->isRegular() || it->isSparkDeleted()) continue;
				const auto txt = it->originalText().text.trimmed();
				if (txt.isEmpty()) continue;
				recent.push_back({
					static_cast<MsgId>(it->id.bare),
					it->from() ? it->from()->name() : target->name(),
					txt.left(400),
				});
			}
		}
		std::reverse(recent.begin(), recent.end());

		if (recent.empty()) {
			box->addRow(
				object_ptr<::Ui::FlatLabel>(
					box,
					Spark::TrValue("No recent text messages loaded.", "Нет загруженных текстовых сообщений.", "Keine aktuellen Textnachrichten geladen."),
					st::boxDividerLabel),
				st::boxRowPadding);
		} else {
			for (const auto &item : recent) {
				box->addRow(
					object_ptr<::Ui::FlatLabel>(
						box,
						rpl::single(item.sender + QStringLiteral(": ") + item.original),
						st::boxLabel),
					st::boxRowPadding);
				const auto transVar = box->lifetime().make_state<rpl::variable<QString>>(
					Spark::Tr("🌐 Translating locally…", "🌐 Локальный перевод…", "🌐 Lokale Übersetzung…"));
				const auto transLbl = box->addRow(
					object_ptr<::Ui::FlatLabel>(box, transVar->value(), st::boxDividerLabel),
					st::boxRowPadding);
				transLbl->setSelectable(true);
				::Ui::AddDivider(layout);

				const auto weakBox = base::make_weak(box.get());
				RequestLiveDualLangTranslation(
					acctId,
					peerId,
					item.msgId,
					item.original,
					[weakBox, transVar](QString translated) {
						if (weakBox) {
							*transVar = QStringLiteral("🌐 ") + translated;
						}
					});
			}
		}

		box->addButton(
			Spark::TrValue("Close", "Закрыть", "Schließen"),
			[box] { box->closeBox(); });
	});

	controller->show(std::move(box), ::Ui::LayerOption::KeepOther);
}

// ---------------------------------------------------------------------------
// #9 Offline Chat Insights Dashboard
// ---------------------------------------------------------------------------
void ShowChatInsightsBox(
		Window::SessionController *controller,
		PeerData *peer) {
	if (!controller || SparkSettings::streamerMode()) {
		return;
	}
	PeerData *target = peer ? peer : controller->activeChatCurrent().peer();
	if (!target) {
		controller->showToast(Spark::Tr(
			"Open a chat first to view Chat Insights.",
			"Откройте чат, чтобы посмотреть аналитику.",
			"Öffne zuerst einen Chat für die Statistiken."));
		return;
	}
	const auto history = controller->session().data().historyLoaded(target);
	if (!history) {
		return;
	}
	const auto insights = std::make_shared<ChatInsightsData>(ComputeChatInsights(history));

	auto box = Box([=](not_null<::Ui::GenericBox*> box) {
		box->setWidth(st::boxWideWidth);
		box->setTitle(rpl::single(Spark::Tr(
			"Chat Insights · %1",
			"Аналитика чата · %1",
			"Chat-Einblicke · %1").arg(insights->peerTitle)));

		const auto layout = box->verticalLayout();

		box->addRow(
			object_ptr<::Ui::FlatLabel>(
				box,
				rpl::single(Spark::Tr(
					"Analyzed %1 loaded messages offline · Avg reply: %2 · Median reply: %3 (%4 turns)",
					"Проанализировано офлайн: %1 сообщ. · Ср. ответ: %2 · Медиана: %3 (%4 реплик)",
					"%1 Nachrichten offline analysiert · Ø Antwort: %2 · Median: %3 (%4 Wechsel)")
					.arg(insights->totalMessages)
					.arg(FormatDurationShort(insights->avgReplySec))
					.arg(FormatDurationShort(insights->medianReplySec))
					.arg(insights->replySamples)),
				st::boxLabel),
			st::boxRowPadding);

		::Ui::AddSkip(layout);
		::Ui::AddSubsectionTitle(
			layout,
			Spark::TrValue(
				"Activity by Hour of Day (00:00 – 23:00)",
				"Активность по часам суток (00:00 – 23:00)",
				"Aktivität nach Tageszeit (00:00 – 23:00)"));
		box->addRow(
			object_ptr<HourlyBarChartWidget>(box, insights->byHour),
			st::boxRowPadding);

		::Ui::AddSkip(layout);
		::Ui::AddSubsectionTitle(
			layout,
			Spark::TrValue("Media Breakdown", "Распределение по типам", "Medienverteilung"));
		box->addRow(
			object_ptr<::Ui::FlatLabel>(
				box,
				rpl::single(Spark::Tr(
					"Text: %1 · Photos: %2 · Videos: %3 · Voices: %4 · Video Circles: %5 · Files: %6",
					"Текст: %1 · Фото: %2 · Видео: %3 · Голосовые: %4 · Кружочки: %5 · Файлы: %6",
					"Text: %1 · Fotos: %2 · Videos: %3 · Sprache: %4 · Videokreise: %5 · Dateien: %6")
					.arg(insights->textMessages)
					.arg(insights->photoMessages)
					.arg(insights->videoMessages)
					.arg(insights->voiceMessages)
					.arg(insights->roundMessages)
					.arg(insights->fileMessages)),
				st::boxDividerLabel),
			st::boxRowPadding);

		if (!insights->topSenders.empty()) {
			::Ui::AddSkip(layout);
			::Ui::AddSubsectionTitle(
				layout,
				Spark::TrValue("Top Senders", "Самые активные участники", "Top-Absender"));
			QStringList lines;
			for (std::size_t i = 0; i < insights->topSenders.size(); ++i) {
				const auto &[name, cnt] = insights->topSenders[i];
				const int pct = (insights->totalMessages > 0)
					? int((cnt * 100) / insights->totalMessages)
					: 0;
				lines.push_back(QStringLiteral("%1. %2 — %3 (%4%)")
					.arg(i + 1).arg(name).arg(cnt).arg(pct));
			}
			const auto sLbl = box->addRow(
				object_ptr<::Ui::FlatLabel>(box, rpl::single(lines.join(QLatin1Char('\n'))), st::boxLabel),
				st::boxRowPadding);
			sLbl->setSelectable(true);
		}

		if (!insights->topWords.empty()) {
			::Ui::AddSkip(layout);
			::Ui::AddSubsectionTitle(
				layout,
				Spark::TrValue("Top Frequent Words", "Частые слова", "Häufigste Wörter"));
			QStringList words;
			for (const auto &[w, cnt] : insights->topWords) {
				words.push_back(QStringLiteral("%1 (%2)").arg(w).arg(cnt));
			}
			const auto wLbl = box->addRow(
				object_ptr<::Ui::FlatLabel>(box, rpl::single(words.join(QStringLiteral(" · "))), st::boxDividerLabel),
				st::boxRowPadding);
			wLbl->setSelectable(true);
		}

		box->addLeftButton(
			Spark::TrValue("Copy PNG Card", "Копировать PNG", "PNG kopieren"),
			[box, insights] {
				const QImage card = RenderInsightsCardPng(*insights);
				QGuiApplication::clipboard()->setImage(card);
				box->showToast(Spark::Tr(
					"Insights card copied to clipboard!",
					"Карточка аналитики скопирована в буфер обмена!",
					"Statistik-Karte in Zwischenablage kopiert!"));
			});

		box->addButton(
			Spark::TrValue("Save PNG Card…", "Сохранить PNG…", "PNG speichern…"),
			[box, insights] {
				const QImage card = RenderInsightsCardPng(*insights);
				FileDialog::GetWritePath(
					QPointer<QWidget>(box.get()),
					Spark::Tr("Save Chat Insights Card", "Сохранить карточку аналитики", "Chat-Statistik speichern"),
					QStringLiteral("PNG Image (*.png)"),
					QStringLiteral("spark_chat_insights.png"),
					[boxWeak = base::make_weak(box.get()), card](const QString &path) {
						if (path.isEmpty()) return;
						if (card.save(path, "PNG")) {
							if (const auto b = boxWeak.get()) {
								b->showToast(Spark::Tr(
									"Saved PNG card!",
									"PNG-карточка сохранена!",
									"PNG-Karte gespeichert!"));
							}
						}
					});
			});

		box->addButton(
			Spark::TrValue("Close", "Закрыть", "Schließen"),
			[box] { box->closeBox(); });
	});

	controller->show(std::move(box), ::Ui::LayerOption::KeepOther);
}

} // namespace Spark::Ui
#endif // SPARK_DESKTOP_BUILD
