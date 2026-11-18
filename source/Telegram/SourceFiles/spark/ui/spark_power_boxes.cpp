// Spark Desktop - Native Telegram UI boxes for Power Tools & Productivity.
#include "spark/ui/spark_power_boxes.h"

#if defined(SPARK_DESKTOP_BUILD)

#include "spark/features/spark_power_tools.h"
#include "spark/spark_settings.h"
#include "spark/storage/spark_database.h"

#include "api/api_common.h"
#include "api/api_sending.h"
#include "apiwrap.h"
#include "base/unixtime.h"
#include "base/weak_ptr.h"
#include "boxes/abstract_box.h"
#include "core/application.h"
#include "core/core_settings.h"
#include "core/file_utilities.h"
#include "data/data_chat_participant_status.h"
#include "data/data_document.h"
#include "data/data_document_media.h"
#include "data/data_file_origin.h"
#include "data/data_media_types.h"
#include "data/data_peer.h"
#include "data/data_photo.h"
#include "data/data_photo_media.h"
#include "data/data_session.h"
#include "data/data_user.h"
#include "history/history.h"
#include "history/history_item.h"
#include "history/view/history_view_element.h"
#include "main/main_session.h"
#include "settings/settings_common.h"
#include "storage/localimageloader.h"
#include "storage/storage_media_prepare.h"
#include "ui/boxes/confirm_box.h"
#include "ui/chat/attach/attach_prepare.h"
#include "ui/image/image.h"
#include "ui/layers/generic_box.h"
#include "ui/painter.h"
#include "ui/rp_widget.h"
#include "ui/text/text_entity.h"
#include "ui/toast/toast.h"
#include "ui/userpic_view.h"
#include "ui/vertical_list.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/checkbox.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/widgets/labels.h"
#include "ui/widgets/popup_menu.h"
#include "ui/wrap/vertical_layout.h"
#include "window/window_controller.h"
#include "window/window_session_controller.h"
#include "styles/style_boxes.h"
#include "styles/style_chat_helpers.h"
#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "styles/style_settings.h"
#include "styles/style_widgets.h"

#include <QtCore/QDate>
#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QLocale>
#include <QtCore/QPointer>
#include <QtCore/QSaveFile>
#include <QtCore/QTime>
#include <QtCore/QTimeZone>
#include <QtGui/QClipboard>
#include <QtGui/QContextMenuEvent>
#include <QtGui/QCursor>
#include <QtGui/QFont>
#include <QtGui/QFontMetricsF>
#include <QtGui/QGuiApplication>
#include <QtGui/QImage>
#include <QtGui/QLinearGradient>
#include <QtGui/QPainter>
#include <QtGui/QPainterPath>
#include <QtGui/QTextOption>

#include <crl/crl_on_main.h>
#include <rpl/rpl.h>

#include <algorithm>
#include <limits>
#include <map>
#include <memory>
#include <set>
#include <utility>
#include <vector>

namespace Spark::Ui {
namespace {

enum class ShotStyle {
	MidnightAurora = 0,
	TelegramTheme = 1,
	MinimalSlate = 2,
};

enum class ExportFormat {
	Html = 0,
	Json = 1,
};

struct ShotItemSnapshot {
	not_null<PeerData*> from;
	::Ui::PeerUserpicView userpicView;
	QString senderName;
	QString text;
	TimeId date = 0;
	PhotoData *photo = nullptr;
	FullMsgId fullId;
};

struct ExportMessage {
	MsgId msgId = 0;
	TimeId date = 0;
	QString senderName;
	QString text;
	bool deleted = false;
	bool outgoing = false;
};

[[nodiscard]] AccountId AccountIdForController(
		not_null<Window::SessionController*> controller) {
	return static_cast<AccountId>(controller->session().userId().bare);
}

[[nodiscard]] ::PeerId ToTdPeerId(PeerId id) {
	return ::PeerId(static_cast<uint64>(id));
}

[[nodiscard]] QString FormatLocalTimestamp(TimeId seconds) {
	if (seconds <= 0) {
		return u"Unknown time"_q;
	}
	const auto dt = QDateTime::fromSecsSinceEpoch(seconds).toLocalTime();
	return QLocale().toString(dt, QLocale::ShortFormat);
}

[[nodiscard]] QString FormatIsoTimestamp(TimeId seconds) {
	if (seconds <= 0) {
		return QString();
	}
	return QDateTime::fromSecsSinceEpoch(seconds, QTimeZone::utc())
		.toString(Qt::ISODate);
}

[[nodiscard]] QColor SenderAccentColor(const PeerData *from, ShotStyle style) {
	static constexpr std::array<QRgb, 7> kDarkAccents = {
		0xFFF87171,
		0xFFFB923C,
		0xFFC084FC,
		0xFF4ADE80,
		0xFF2DD4BF,
		0xFF60A5FA,
		0xFFF472B6,
	};
	static constexpr std::array<QRgb, 7> kLightAccents = {
		0xFFDC2626,
		0xFFEA580C,
		0xFF9333EA,
		0xFF16A34A,
		0xFF0D9488,
		0xFF2563EB,
		0xFFDB2777,
	};
	const auto idx = from ? static_cast<std::size_t>(from->colorIndex() % 7) : 0;
	if (style == ShotStyle::TelegramTheme) {
		return st::windowActiveTextFg->c;
	}
	return QColor::fromRgb(
		(style == ShotStyle::MinimalSlate)
			? kLightAccents[idx]
			: kDarkAccents[idx]);
}

[[nodiscard]] QImage ExtractLoadedPhoto(PhotoData *photo) {
	if (!photo) {
		return {};
	}
	if (const auto media = photo->createMediaView()) {
		if (const auto large = media->image(Data::PhotoSize::Large)) {
			return large->original();
		}
	}
	return {};
}

[[nodiscard]] QImage RenderMessageShotImage(
		std::vector<ShotItemSnapshot> &items,
		ShotStyle style,
		bool showSenderAndAvatar,
		bool showTimestamp) {
	constexpr auto kLogicalWidth = 540;
	constexpr auto kOuterPad = 26;
	constexpr auto kCardGap = 12;
	constexpr auto kCardPadX = 18;
	constexpr auto kCardPadY = 16;
	constexpr auto kAvatarSize = 38;
	constexpr auto kAvatarGap = 12;
	constexpr auto kCardRadius = 16.0;
	constexpr auto kOuterRadius = 22.0;

	const auto contentMaxWidth = kLogicalWidth - 2 * kOuterPad - 2 * kCardPadX;

	auto senderFont = QFont(QGuiApplication::font());
	senderFont.setPointSizeF(10.5);
	senderFont.setWeight(QFont::DemiBold);

	auto bodyFont = QFont(QGuiApplication::font());
	bodyFont.setPointSizeF(10.5);

	auto metaFont = QFont(QGuiApplication::font());
	metaFont.setPointSizeF(8.5);

	const QFontMetricsF senderFm(senderFont);
	const QFontMetricsF bodyFm(bodyFont);
	const QFontMetricsF metaFm(metaFont);

	QTextOption wrapOpt(Qt::AlignLeft | Qt::AlignTop);
	wrapOpt.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);

	struct CardLayout {
		int cardHeight = 0;
		int headerHeight = 0;
		int photoHeight = 0;
		int photoWidth = 0;
		int textHeight = 0;
		int footerHeight = 0;
		QImage photo;
		QString text;
		QString timestamp;
	};

	std::vector<CardLayout> layouts;
	layouts.reserve(items.size());

	int totalCardsHeight = 0;
	for (std::size_t i = 0; i < items.size(); ++i) {
		auto &entry = items[i];
		CardLayout cl;
		cl.photo = ExtractLoadedPhoto(entry.photo);
		cl.text = entry.text;
		if (cl.text.isEmpty() && cl.photo.isNull()) {
			cl.text = u"[Message]"_q;
		}
		if (showTimestamp) {
			cl.timestamp = FormatLocalTimestamp(entry.date);
		}

		const auto textLeftOffset = showSenderAndAvatar
			? (kAvatarSize + kAvatarGap)
			: 0;
		const auto innerWidth = contentMaxWidth - textLeftOffset;

		if (showSenderAndAvatar) {
			cl.headerHeight = static_cast<int>(
				std::ceil(senderFm.height())) + 6;
		}

		if (!cl.photo.isNull()) {
			const auto maxPhotoW = innerWidth;
			const auto maxPhotoH = 260;
			const auto scaled = cl.photo.size().scaled(
				maxPhotoW,
				maxPhotoH,
				Qt::KeepAspectRatio);
			cl.photoWidth = (std::max)(1, scaled.width());
			cl.photoHeight = (std::max)(1, scaled.height());
		}

		if (!cl.text.isEmpty()) {
			const auto bounds = bodyFm.boundingRect(
				QRectF(0, 0, innerWidth, 10000),
				Qt::TextWordWrap | Qt::AlignLeft,
				cl.text);
			cl.textHeight = static_cast<int>(std::ceil(bounds.height()));
		}

		if (showTimestamp && !cl.timestamp.isEmpty()) {
			cl.footerHeight = static_cast<int>(
				std::ceil(metaFm.height())) + 4;
		}

		int bodySum = cl.headerHeight;
		if (cl.photoHeight > 0) {
			bodySum += cl.photoHeight + (cl.textHeight > 0 ? 8 : 0);
		}
		bodySum += cl.textHeight;
		if (cl.footerHeight > 0) {
			bodySum += 6 + cl.footerHeight;
		}
		if (showSenderAndAvatar) {
			bodySum = (std::max)(bodySum, kAvatarSize);
		}

		cl.cardHeight = bodySum + 2 * kCardPadY;
		totalCardsHeight += cl.cardHeight;
		if (i + 1 < items.size()) {
			totalCardsHeight += kCardGap;
		}
		layouts.push_back(std::move(cl));
	}

	const auto footerBrandHeight = 20;
	const auto logicalHeight = 2 * kOuterPad
		+ totalCardsHeight
		+ footerBrandHeight;

	QImage image(
		kLogicalWidth * 2,
		logicalHeight * 2,
		QImage::Format_ARGB32_Premultiplied);
	image.setDevicePixelRatio(2.0);
	image.fill(Qt::transparent);

	QPainter p(&image);
	p.setRenderHints(
		QPainter::Antialiasing
			| QPainter::TextAntialiasing
			| QPainter::SmoothPixmapTransform);

	const QRectF outerRect(0, 0, kLogicalWidth, logicalHeight);
	QPainterPath outerClip;
	outerClip.addRoundedRect(outerRect, kOuterRadius, kOuterRadius);
	p.setClipPath(outerClip);

	QColor cardBg;
	QColor cardBorder;
	QColor bodyText;
	QColor subText;

	switch (style) {
	case ShotStyle::MidnightAurora: {
		QLinearGradient grad(outerRect.topLeft(), outerRect.bottomRight());
		grad.setColorAt(0.0, QColor(15, 23, 42));
		grad.setColorAt(0.55, QColor(30, 27, 75));
		grad.setColorAt(1.0, QColor(15, 45, 76));
		p.fillRect(outerRect, grad);
		cardBg = QColor(22, 31, 52, 236);
		cardBorder = QColor(129, 140, 248, 70);
		bodyText = QColor(248, 250, 252);
		subText = QColor(148, 163, 184);
		break;
	}
	case ShotStyle::TelegramTheme: {
		const auto baseBg = st::windowBg->c;
		const auto altBg = st::windowBgOver->c;
		QLinearGradient grad(outerRect.topLeft(), outerRect.bottomRight());
		grad.setColorAt(0.0, altBg);
		grad.setColorAt(1.0, baseBg.darker(108));
		p.fillRect(outerRect, grad);
		cardBg = baseBg;
		cardBorder = st::windowSubTextFg->c;
		cardBorder.setAlpha(45);
		bodyText = st::windowFg->c;
		subText = st::windowSubTextFg->c;
		break;
	}
	case ShotStyle::MinimalSlate: {
		QLinearGradient grad(outerRect.topLeft(), outerRect.bottomRight());
		grad.setColorAt(0.0, QColor(241, 245, 249));
		grad.setColorAt(1.0, QColor(226, 232, 240));
		p.fillRect(outerRect, grad);
		cardBg = QColor(255, 255, 255, 246);
		cardBorder = QColor(203, 213, 225);
		bodyText = QColor(15, 23, 42);
		subText = QColor(100, 116, 139);
		break;
	}
	}

	int y = kOuterPad;
	for (std::size_t i = 0; i < items.size(); ++i) {
		auto &entry = items[i];
		const auto &cl = layouts[i];
		const QRectF cardRect(
			kOuterPad,
			y,
			kLogicalWidth - 2 * kOuterPad,
			cl.cardHeight);

		QPainterPath cardPath;
		cardPath.addRoundedRect(cardRect, kCardRadius, kCardRadius);
		p.fillPath(cardPath, cardBg);
		p.setPen(QPen(cardBorder, 1.0));
		p.drawPath(cardPath);

		const auto contentX = kOuterPad + kCardPadX;
		const auto contentY = y + kCardPadY;
		const auto textX = showSenderAndAvatar
			? (contentX + kAvatarSize + kAvatarGap)
			: contentX;
		const auto innerWidth = contentMaxWidth
			- (showSenderAndAvatar ? (kAvatarSize + kAvatarGap) : 0);

		if (showSenderAndAvatar) {
			entry.from->paintUserpic(
				p,
				entry.userpicView,
				contentX,
				contentY,
				kAvatarSize,
				true);
		}

		int curY = contentY;
		if (showSenderAndAvatar) {
			p.setFont(senderFont);
			p.setPen(SenderAccentColor(entry.from, style));
			const auto elidedName = senderFm.elidedText(
				entry.senderName,
				Qt::ElideRight,
				innerWidth);
			p.drawText(
				QRectF(textX, curY, innerWidth, cl.headerHeight),
				Qt::AlignLeft | Qt::AlignTop,
				elidedName);
			curY += cl.headerHeight;
		}

		if (!cl.photo.isNull() && cl.photoHeight > 0) {
			const QRectF photoRect(textX, curY, cl.photoWidth, cl.photoHeight);
			p.save();
			QPainterPath photoClip;
			photoClip.addRoundedRect(photoRect, 10.0, 10.0);
			p.setClipPath(photoClip);
			p.drawImage(photoRect, cl.photo);
			p.restore();
			curY += cl.photoHeight + (cl.textHeight > 0 ? 8 : 0);
		}

		if (!cl.text.isEmpty() && cl.textHeight > 0) {
			p.setFont(bodyFont);
			p.setPen(bodyText);
			p.drawText(
				QRectF(textX, curY, innerWidth, cl.textHeight + 4),
				cl.text,
				wrapOpt);
			curY += cl.textHeight;
		}

		if (showTimestamp && !cl.timestamp.isEmpty()) {
			curY += 6;
			p.setFont(metaFont);
			p.setPen(subText);
			p.drawText(
				QRectF(textX, curY, innerWidth, cl.footerHeight),
				Qt::AlignRight | Qt::AlignTop,
				cl.timestamp);
		}

		y += cl.cardHeight + kCardGap;
	}

	p.setFont(metaFont);
	p.setPen(subText);
	p.drawText(
		QRectF(
			kOuterPad,
			logicalHeight - kOuterPad - 12,
			kLogicalWidth - 2 * kOuterPad,
			18),
		Qt::AlignRight | Qt::AlignVCenter,
		u"Spark Desktop"_q);

	return image;
}

[[nodiscard]] bool WriteBytesAtomically(
		const QString &path,
		const QByteArray &data,
		QString *errorOut = nullptr) {
	QSaveFile file(path);
	if (!file.open(QIODevice::WriteOnly)) {
		if (errorOut) {
			*errorOut = file.errorString();
		}
		return false;
	}
	if (file.write(data) != data.size() || !file.commit()) {
		if (errorOut) {
			*errorOut = file.errorString();
		}
		return false;
	}
	return true;
}

[[nodiscard]] QString BuildDarkModeArchiveHtml(
		const QString &peerName,
		PeerId peerId,
		const std::vector<ExportMessage> &messages) {
	QJsonArray itemsJson;
	for (const auto &m : messages) {
		QJsonObject obj;
		obj.insert(u"id"_q, static_cast<qint64>(m.msgId));
		obj.insert(u"sender"_q, m.senderName);
		obj.insert(u"date"_q, FormatLocalTimestamp(m.date));
		obj.insert(u"text"_q, m.text);
		obj.insert(u"deleted"_q, m.deleted);
		obj.insert(u"out"_q, m.outgoing);
		itemsJson.append(obj);
	}
	const auto jsonPayload = QString::fromUtf8(
		QJsonDocument(itemsJson).toJson(QJsonDocument::Compact))
		.replace(u"</"_q, u"<\\/"_q);

	const auto titleEscaped = peerName.toHtmlEscaped();
	return uR"html(<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>Spark Archive — )html"_q
		+ titleEscaped
		+ uR"html(</title>
<style>
:root { color-scheme: dark; --bg:#0b1120; --card:#131c31; --border:#233252; --text:#e2e8f0; --muted:#94a3b8; --accent:#60a5fa; --del:#f87171; }
* { box-sizing: border-box; }
body { margin:0; font-family: system-ui, -apple-system, Segoe UI, Roboto, sans-serif; background:var(--bg); color:var(--text); }
header { position:sticky; top:0; z-index:10; background:rgba(11,17,32,.92); backdrop-filter:blur(8px); border-bottom:1px solid var(--border); padding:14px 20px; display:flex; flex-wrap:wrap; gap:12px; align-items:center; justify-content:space-between; }
h1 { margin:0; font-size:16px; font-weight:600; }
.meta { color:var(--muted); font-size:12px; }
input[type=search] { width:min(360px, 100%); padding:8px 12px; border-radius:8px; border:1px solid var(--border); background:var(--card); color:var(--text); font-size:13px; }
main { max-width:900px; margin:18px auto 48px; padding:0 16px; display:flex; flex-direction:column; gap:10px; }
.msg { background:var(--card); border:1px solid var(--border); border-radius:12px; padding:12px 14px; }
.msg.deleted { border-color:rgba(248,113,113,.45); }
.msg-head { display:flex; justify-content:space-between; gap:10px; font-size:12px; margin-bottom:6px; }
.sender { font-weight:600; color:var(--accent); }
.badge { color:var(--del); font-weight:600; margin-left:6px; }
.time { color:var(--muted); }
.body { white-space:pre-wrap; word-break:break-word; font-size:14px; line-height:1.45; }
</style>
</head>
<body>
<header>
  <div>
    <h1>)html"_q
		+ titleEscaped
		+ uR"html(</h1>
    <div class="meta">Peer ID: )html"_q
		+ QString::number(peerId)
		+ uR"html( · <span id="count"></span></div>
  </div>
  <input id="q" type="search" placeholder="Filter messages or senders..." autocomplete="off">
</header>
<main id="list"></main>
<script>
const DATA = )html"_q
		+ jsonPayload
		+ uR"html(;
const listEl = document.getElementById('list');
const countEl = document.getElementById('count');
const qEl = document.getElementById('q');
function render(filter) {
  const f = (filter || '').trim().toLowerCase();
  const frag = document.createDocumentFragment();
  let shown = 0;
  for (const m of DATA) {
    if (f && !m.text.toLowerCase().includes(f) && !m.sender.toLowerCase().includes(f)) continue;
    shown++;
    const card = document.createElement('article');
    card.className = 'msg' + (m.deleted ? ' deleted' : '');
    const head = document.createElement('div');
    head.className = 'msg-head';
    const left = document.createElement('span');
    const sender = document.createElement('span');
    sender.className = 'sender';
    sender.textContent = m.sender || 'Unknown';
    left.appendChild(sender);
    if (m.deleted) {
      const b = document.createElement('span');
      b.className = 'badge';
      b.textContent = '[Deleted]';
      left.appendChild(b);
    }
    const time = document.createElement('span');
    time.className = 'time';
    time.textContent = m.date + ' · #' + m.id;
    head.appendChild(left);
    head.appendChild(time);
    const body = document.createElement('div');
    body.className = 'body';
    body.textContent = m.text;
    card.appendChild(head);
    card.appendChild(body);
    frag.appendChild(card);
  }
  listEl.replaceChildren(frag);
  countEl.textContent = shown + ' / ' + DATA.length + ' messages';
}
qEl.addEventListener('input', () => render(qEl.value));
render('');
</script>
</body>
</html>
)html"_q;
}

[[nodiscard]] QByteArray BuildArchiveJsonBytes(
		const QString &peerName,
		PeerId peerId,
		const std::vector<ExportMessage> &messages) {
	QJsonArray arr;
	for (const auto &m : messages) {
		QJsonObject obj;
		obj.insert(u"msg_id"_q, static_cast<qint64>(m.msgId));
		obj.insert(u"date_unix"_q, static_cast<qint64>(m.date));
		obj.insert(u"date_iso"_q, FormatIsoTimestamp(m.date));
		obj.insert(u"sender"_q, m.senderName);
		obj.insert(u"text"_q, m.text);
		obj.insert(u"deleted"_q, m.deleted);
		obj.insert(u"outgoing"_q, m.outgoing);
		arr.append(obj);
	}
	QJsonObject root;
	root.insert(u"peer_id"_q, static_cast<qint64>(peerId));
	root.insert(u"peer_name"_q, peerName);
	root.insert(
		u"exported_at"_q,
		QDateTime::currentDateTimeUtc().toString(Qt::ISODate));
	root.insert(u"message_count"_q, static_cast<qint64>(messages.size()));
	root.insert(u"messages"_q, arr);
	return QJsonDocument(root).toJson(QJsonDocument::Indented);
}

[[nodiscard]] QString DescribeItemTextForArchive(not_null<HistoryItem*> item) {
	auto text = item->originalText().text;
	if (const auto media = item->media()) {
		if (media->photo()) {
			return text.isEmpty() ? u"[Photo]"_q : u"[Photo] %1"_q.arg(text);
		}
		if (const auto doc = media->document()) {
			const auto name = doc->filename().isEmpty()
				? u"Document"_q
				: doc->filename();
			return text.isEmpty()
				? u"[File: %1]"_q.arg(name)
				: u"[File: %1] %2"_q.arg(name, text);
		}
	}
	return text;
}

} // namespace

void ShowMessageShotBox(
		not_null<Window::SessionController*> controller,
		not_null<HistoryItem*> item) {
	ShowMessageShotForItems(controller, { item });
}

void ShowMessageShotForItems(
		not_null<Window::SessionController*> controller,
		std::vector<not_null<HistoryItem*>> items) {
	if (items.empty()) {
		return;
	}

	struct ShotState {
		std::vector<ShotItemSnapshot> snapshots;
		ShotStyle style = ShotStyle::MidnightAurora;
		bool showSenderAndAvatar = true;
		bool showTimestamp = true;
		QImage rendered;
	};

	auto box = Box([items = std::move(items)](not_null<::Ui::GenericBox*> box) {
		const auto state = box->lifetime().make_state<ShotState>();
		state->snapshots.reserve(items.size());
		for (const auto &item : items) {
			const auto from = item->from();
			from->loadUserpic();
			PhotoData *photo = nullptr;
			if (const auto media = item->media()) {
				photo = media->photo();
				if (photo) {
					const auto mv = photo->createMediaView();
					if (!mv || !mv->image(Data::PhotoSize::Large)) {
						photo->load(item->fullId());
					}
				}
			}
			state->snapshots.push_back(ShotItemSnapshot{
				.from = from,
				.userpicView = from->createUserpicView(),
				.senderName = from->name(),
				.text = item->originalText().text,
				.date = item->date(),
				.photo = photo,
				.fullId = item->fullId(),
			});
		}

		box->setTitle(rpl::single(u"Message Shot"_q));
		box->setWidth(st::boxWideWidth);

		const auto layout = box->verticalLayout();
		::Ui::AddSkip(layout);
		::Ui::AddSubsectionTitle(layout, rpl::single(u"Card Preview"_q));

		const auto previewWidget = box->addRow(
			object_ptr<::Ui::RpWidget>(box),
			st::boxRowPadding);

		const auto rebuildRender = [=] {
			state->rendered = RenderMessageShotImage(
				state->snapshots,
				state->style,
				state->showSenderAndAvatar,
				state->showTimestamp);
			const auto availW = (std::max)(
				240,
				st::boxWideWidth
					- st::boxRowPadding.left()
					- st::boxRowPadding.right());
			const auto imgSize = state->rendered.deviceIndependentSize();
			const auto scaledH = (imgSize.width() > 0)
				? static_cast<int>(std::ceil(
					imgSize.height() * (availW / imgSize.width())))
				: 160;
			const auto cappedH = std::clamp(scaledH, 100, 360);
			previewWidget->resize(availW, cappedH);
			previewWidget->setMinimumHeight(cappedH);
			previewWidget->setMaximumHeight(cappedH);
			previewWidget->update();
			if (layout->width() > 0) {
				layout->resizeToWidth(layout->width());
			}
		};

		previewWidget->paintOn([=](QPainter &p) {
			if (state->rendered.isNull()) {
				return;
			}
			p.setRenderHint(QPainter::SmoothPixmapTransform, true);
			const auto bounds = previewWidget->rect();
			const auto imgSize = state->rendered.deviceIndependentSize().toSize();
			const auto fitted = imgSize.scaled(
				bounds.size(),
				Qt::KeepAspectRatio);
			const auto target = QRect(
				bounds.x() + (bounds.width() - fitted.width()) / 2,
				bounds.y() + (bounds.height() - fitted.height()) / 2,
				fitted.width(),
				fitted.height());
			p.drawImage(target, state->rendered);
		});

		::Ui::AddSkip(layout);
		::Ui::AddSubsectionTitle(layout, rpl::single(u"Card Style"_q));

		const auto styleGroup = std::make_shared<::Ui::RadioenumGroup<ShotStyle>>(
			state->style);
		const auto addStyleRadio = [&](ShotStyle value, const QString &label) {
			box->addRow(
				object_ptr<::Ui::Radioenum<ShotStyle>>(
					box,
					styleGroup,
					value,
					label,
					st::defaultCheckbox),
				st::boxRowPadding);
		};
		addStyleRadio(ShotStyle::MidnightAurora, u"Midnight Aurora"_q);
		addStyleRadio(ShotStyle::TelegramTheme, u"Telegram Theme"_q);
		addStyleRadio(ShotStyle::MinimalSlate, u"Minimal Slate"_q);

		styleGroup->setChangedCallback([=](ShotStyle next) {
			state->style = next;
			rebuildRender();
		});

		::Ui::AddSkip(layout);
		::Ui::AddSubsectionTitle(layout, rpl::single(u"Card Options"_q));

		const auto senderToggle = box->addRow(
			object_ptr<::Ui::Checkbox>(
				box,
				u"Show Sender & Avatar"_q,
				state->showSenderAndAvatar,
				st::defaultCheckbox),
			st::boxRowPadding);
		senderToggle->checkedChanges(
		) | rpl::on_next([=](bool checked) {
			state->showSenderAndAvatar = checked;
			rebuildRender();
		}, senderToggle->lifetime());

		const auto timeToggle = box->addRow(
			object_ptr<::Ui::Checkbox>(
				box,
				u"Show Timestamp"_q,
				state->showTimestamp,
				st::defaultCheckbox),
			st::boxRowPadding);
		timeToggle->checkedChanges(
		) | rpl::on_next([=](bool checked) {
			state->showTimestamp = checked;
			rebuildRender();
		}, timeToggle->lifetime());

		rebuildRender();

		box->addLeftButton(rpl::single(u"Copy Image"_q), [=] {
			rebuildRender();
			if (state->rendered.isNull()) {
				return;
			}
			QGuiApplication::clipboard()->setImage(state->rendered);
			box->showToast(u"Message shot copied to clipboard."_q);
		});

		box->addButton(rpl::single(u"Save PNG..."_q), [=] {
			rebuildRender();
			::FileDialog::GetWritePath(
				QPointer<QWidget>(box.get()),
				u"Save Message Shot"_q,
				u"PNG Image (*.png);;"_q + ::FileDialog::AllFilesFilter(),
				filedialogDefaultName(u"spark_message_shot"_q, u".png"_q),
				crl::guard(box, [=](QString &&path) {
					if (path.isEmpty()) {
						return;
					}
					if (state->rendered.save(path, "PNG")) {
						box->showToast(u"Saved message shot to %1."_q.arg(
							QFileInfo(path).fileName()));
					} else {
						box->showToast(u"Failed to save PNG image."_q);
					}
				}));
		});

		box->addButton(rpl::single(u"Close"_q), [=] {
			box->closeBox();
		});
	});

	controller->show(std::move(box), ::Ui::LayerOption::KeepOther);
}

void ShowLocalBookmarksBox(
		not_null<Window::SessionController*> controller) {
	PowerTools::ensureLoaded();
	const auto accountId = AccountIdForController(controller);
	const auto weakController = base::make_weak(controller.get());

	auto box = Box([=](not_null<::Ui::GenericBox*> box) {
		box->setTitle(rpl::single(u"Local Bookmarks"_q));
		box->setWidth(st::boxWideWidth);

		const auto searchField = box->addRow(
			object_ptr<::Ui::InputField>(
				box,
				st::defaultInputField,
				::Ui::InputField::Mode::SingleLine,
				rpl::single(u"Search bookmarks..."_q)),
			st::boxRowPadding);
		box->setFocusCallback([=] {
			searchField->setFocusFast();
		});

		::Ui::AddSkip(box->verticalLayout());
		const auto listLayout = box->addRow(
			object_ptr<::Ui::VerticalLayout>(box),
			QMargins());

		const auto jumpToBookmark = [=](const BookmarkEntry &entry) {
			const auto ctrl = weakController.get();
			if (!ctrl) {
				return;
			}
			const auto peer = ctrl->session().data().peerLoaded(
				ToTdPeerId(entry.peerId));
			if (!peer) {
				box->showToast(
					u"Chat is not loaded in this session yet."_q);
				return;
			}
			ctrl->showPeerHistory(
				peer,
				Window::SectionShow::Way::Forward,
				::MsgId(entry.msgId));
			box->closeBox();
		};

		const auto rebuildList = std::make_shared<Fn<void()>>();
		*rebuildList = [=] {
			listLayout->clear();
			const auto query = searchField->getLastText().trimmed();
			const auto entries = PowerTools::bookmarks(accountId, query);
			if (entries.empty()) {
				listLayout->add(
					object_ptr<::Ui::FlatLabel>(
						listLayout,
						query.isEmpty()
							? u"No local bookmarks saved for this account."_q
							: u"No bookmarks match your search."_q,
						st::boxLabel),
					st::boxRowPadding);
			} else {
				for (const auto &entry : entries) {
					auto title = entry.senderName.isEmpty()
						? entry.peerName
						: entry.peerName.isEmpty()
						? entry.senderName
						: u"%1 · %2"_q.arg(entry.senderName, entry.peerName);
					if (title.isEmpty()) {
						title = u"Chat %1"_q.arg(entry.peerId);
					}
					const auto dateLabel = FormatLocalTimestamp(entry.msgDate);
					const auto row = ::Settings::AddButtonWithLabel(
						listLayout,
						rpl::single(title),
						rpl::single(dateLabel),
						st::settingsButtonNoIcon);
					row->setClickedCallback([=] {
						jumpToBookmark(entry);
					});
					row->events(
					) | rpl::on_next([=](not_null<QEvent*> e) {
						if (e->type() != QEvent::ContextMenu) {
							return;
						}
						const auto ce = static_cast<QContextMenuEvent*>(e.get());
						e->accept();
						const auto menu = new ::Ui::PopupMenu(
							box.get(),
							st::popupMenuWithIcons);
						menu->deleteOnHide(true);
						menu->addAction(
							u"Jump to Message"_q,
							[=] { jumpToBookmark(entry); },
							&st::menuIconShowInChat);
						menu->addAction(
							u"Copy Text"_q,
							[=] {
								QGuiApplication::clipboard()->setText(
									entry.textPreview);
								box->showToast(u"Bookmark text copied."_q);
							},
							&st::menuIconCopy);
						menu->addAction(
							u"Remove Bookmark"_q,
							[=] {
								PowerTools::removeBookmark(
									accountId,
									entry.peerId,
									entry.msgId);
								(*rebuildList)();
								box->showToast(u"Bookmark removed."_q);
							},
							&st::menuIconDelete);
						menu->popup(::Ui::PopupMenu::ConstrainToParentScreen(
							menu,
							ce->globalPos()));
					}, row->lifetime());

					const auto snippet = entry.textPreview.trimmed().left(160);
					if (!snippet.isEmpty()) {
						listLayout->add(
							object_ptr<::Ui::FlatLabel>(
								listLayout,
								snippet,
								st::boxDividerLabel),
							st::boxRowPadding);
					}
				}
			}
			if (listLayout->width() > 0) {
				listLayout->resizeToWidth(listLayout->width());
			}
		};

		searchField->changes() | rpl::on_next([=] {
			(*rebuildList)();
		}, box->lifetime());

		PowerTools::bookmarksChanged(
		) | rpl::on_next([=] {
			crl::on_main(box, [=] {
				(*rebuildList)();
			});
		}, box->lifetime());

		(*rebuildList)();
		box->addButton(rpl::single(u"Close"_q), [=] {
			box->closeBox();
		});
	});

	controller->show(std::move(box), ::Ui::LayerOption::KeepOther);
}

void ShowPeerStickyNoteBox(
		not_null<Window::SessionController*> controller,
		not_null<PeerData*> peer) {
	PowerTools::ensureLoaded();
	const auto accountId = AccountIdForController(controller);
	const auto peerId = static_cast<PeerId>(peer->id.value);
	const auto peerName = peer->name();
	const auto initialNote = PowerTools::peerNote(accountId, peerId);

	auto box = Box([=](not_null<::Ui::GenericBox*> box) {
		box->setTitle(rpl::single(u"Sticky Note · %1"_q.arg(peerName)));
		box->setWidth(st::boxWideWidth);

		const auto noteField = box->addRow(
			object_ptr<::Ui::InputField>(
				box,
				st::defaultInputField,
				::Ui::InputField::Mode::MultiLine,
				rpl::single(u"Write a private local note for this chat..."_q),
				initialNote),
			st::boxRowPadding);
		noteField->setMinHeight(120);
		noteField->setMaxHeight(260);
		box->setFocusCallback([=] {
			noteField->setFocusFast();
		});

		::Ui::AddSkip(box->verticalLayout());
		::Ui::AddDividerText(
			box->verticalLayout(),
			rpl::single(
				u"Local-only privacy note: stored strictly in Spark's local "
				u"database on this device and never sent to Telegram."_q));

		box->addLeftButton(rpl::single(u"Clear"_q), [=] {
			noteField->clear();
			PowerTools::setPeerNote(accountId, peerId, QString());
			box->showToast(u"Sticky note cleared."_q);
			box->closeBox();
		});

		box->addButton(rpl::single(u"Save"_q), [=] {
			const auto note = noteField->getLastText().trimmed();
			PowerTools::setPeerNote(accountId, peerId, note);
			box->showToast(note.isEmpty()
				? u"Sticky note cleared."_q
				: u"Sticky note saved locally."_q);
			box->closeBox();
		});

		box->addButton(rpl::single(u"Cancel"_q), [=] {
			box->closeBox();
		});
	});

	controller->show(std::move(box), ::Ui::LayerOption::KeepOther);
}

void ShowRemindMeBox(
		not_null<Window::SessionController*> controller,
		not_null<HistoryItem*> item) {
	PowerTools::ensureLoaded();
	const auto accountId = AccountIdForController(controller);
	const auto peer = item->history()->peer;
	const auto peerId = static_cast<PeerId>(peer->id.value);
	const auto msgId = static_cast<MsgId>(item->id.bare);
	const auto peerName = peer->name();
	auto previewText = item->originalText().text.trimmed().left(160);
	if (previewText.isEmpty()) {
		previewText = u"[Media message]"_q;
	}

	auto box = Box([=](not_null<::Ui::GenericBox*> box) {
		box->setTitle(rpl::single(u"Remind Me"_q));
		box->setWidth(st::boxWideWidth);

		const auto layout = box->verticalLayout();
		::Ui::AddSkip(layout);
		::Ui::AddSubsectionTitle(layout, rpl::single(u"Quick Presets"_q));

		const auto pendingLayout = std::make_shared<::Ui::VerticalLayout*>(
			nullptr);
		const auto refreshPending = std::make_shared<Fn<void()>>();

		const auto scheduleAt = [=](std::int64_t remindAtUnix, const QString &label) {
			ReminderEntry entry;
			entry.accountId = accountId;
			entry.peerId = peerId;
			entry.msgId = msgId;
			entry.peerName = peerName;
			entry.previewText = previewText;
			entry.remindAt = remindAtUnix;
			entry.fired = false;
			(void)PowerTools::addReminder(entry);
			box->showToast(u"Reminder set: %1."_q.arg(label));
			if (*refreshPending) {
				(*refreshPending)();
			}
		};

		::Settings::AddButtonWithIcon(
			layout,
			rpl::single(u"In 15 minutes"_q),
			st::settingsButton,
			{ &st::menuIconReschedule }
		)->setClickedCallback([=] {
			scheduleAt(
				QDateTime::currentSecsSinceEpoch() + 15 * 60,
				u"in 15 minutes"_q);
		});

		::Settings::AddButtonWithIcon(
			layout,
			rpl::single(u"In 1 hour"_q),
			st::settingsButton,
			{ &st::menuIconReschedule }
		)->setClickedCallback([=] {
			scheduleAt(
				QDateTime::currentSecsSinceEpoch() + 60 * 60,
				u"in 1 hour"_q);
		});

		::Settings::AddButtonWithIcon(
			layout,
			rpl::single(u"In 3 hours"_q),
			st::settingsButton,
			{ &st::menuIconReschedule }
		)->setClickedCallback([=] {
			scheduleAt(
				QDateTime::currentSecsSinceEpoch() + 3 * 3600,
				u"in 3 hours"_q);
		});

		::Settings::AddButtonWithIcon(
			layout,
			rpl::single(u"Tomorrow at 09:00"_q),
			st::settingsButton,
			{ &st::menuIconReschedule }
		)->setClickedCallback([=] {
			const auto tomorrow = QDateTime(
				QDate::currentDate().addDays(1),
				QTime(9, 0));
			scheduleAt(tomorrow.toSecsSinceEpoch(), u"tomorrow at 09:00"_q);
		});

		::Ui::AddSkip(layout);
		::Ui::AddSubsectionTitle(layout, rpl::single(u"Custom Delay"_q));

		const auto minutesField = box->addRow(
			object_ptr<::Ui::InputField>(
				box,
				st::defaultInputField,
				::Ui::InputField::Mode::SingleLine,
				rpl::single(u"Minutes from now (e.g. 45)..."_q)),
			st::boxRowPadding);

		::Settings::AddButtonWithIcon(
			layout,
			rpl::single(u"Set Custom Reminder"_q),
			st::settingsButtonLight,
			{ &st::menuIconAdd }
		)->setClickedCallback([=] {
			bool ok = false;
			const auto mins = minutesField->getLastText().trimmed().toLongLong(&ok);
			if (!ok || mins <= 0 || mins > 525600) {
				minutesField->showError();
				box->showToast(u"Enter a valid positive number of minutes."_q);
				return;
			}
			minutesField->clear();
			scheduleAt(
				QDateTime::currentSecsSinceEpoch() + mins * 60,
				u"in %1 min"_q.arg(mins));
		});

		::Ui::AddSkip(layout);
		::Ui::AddSubsectionTitle(
			layout,
			rpl::single(u"Pending Reminders (Click to Cancel)"_q));

		*pendingLayout = box->addRow(
			object_ptr<::Ui::VerticalLayout>(box),
			QMargins());

		*refreshPending = [=] {
			const auto list = *pendingLayout;
			if (!list) {
				return;
			}
			list->clear();
			const auto entries = PowerTools::pendingReminders(accountId);
			if (entries.empty()) {
				list->add(
					object_ptr<::Ui::FlatLabel>(
						list,
						u"No pending reminders."_q,
						st::boxLabel),
					st::boxRowPadding);
			} else {
				for (const auto &r : entries) {
					const auto label = r.peerName.isEmpty()
						? u"Chat %1"_q.arg(r.peerId)
						: r.peerName;
					const auto row = ::Settings::AddButtonWithLabel(
						list,
						rpl::single(label),
						rpl::single(FormatLocalTimestamp(r.remindAt)),
						st::settingsButtonNoIcon);
					row->setClickedCallback([=] {
						PowerTools::removeReminder(r.id);
						box->showToast(u"Reminder cancelled."_q);
						(*refreshPending)();
					});
					if (!r.previewText.isEmpty()) {
						list->add(
							object_ptr<::Ui::FlatLabel>(
								list,
								r.previewText.left(120),
								st::boxDividerLabel),
							st::boxRowPadding);
					}
				}
			}
			if (list->width() > 0) {
				list->resizeToWidth(list->width());
			}
		};

		(*refreshPending)();
		box->addButton(rpl::single(u"Close"_q), [=] {
			box->closeBox();
		});
	});

	controller->show(std::move(box), ::Ui::LayerOption::KeepOther);
}

void ShowSpamAndShadowbanBox(
		not_null<Window::SessionController*> controller) {
	PowerTools::ensureLoaded();
	const auto accountId = AccountIdForController(controller);

	auto box = Box([=](not_null<::Ui::GenericBox*> box) {
		box->setTitle(rpl::single(u"Spam Filters & Shadowban"_q));
		box->setWidth(st::boxWideWidth);

		const auto layout = box->verticalLayout();
		::Ui::AddSkip(layout);
		::Ui::AddSubsectionTitle(layout, rpl::single(u"Local Protection"_q));

		const auto spamToggle = ::Settings::AddButtonWithIcon(
			layout,
			rpl::single(u"Enable Keyword & Regex Spam Filter"_q),
			st::settingsButtonNoIcon);
		spamToggle->toggleOn(rpl::single(PowerTools::spamFilterEnabled()));
		spamToggle->toggledChanges(
		) | rpl::on_next([](bool enabled) {
			PowerTools::setSpamFilterEnabled(enabled);
		}, spamToggle->lifetime());

		const auto shadowToggle = ::Settings::AddButtonWithIcon(
			layout,
			rpl::single(u"Enable Local Peer Shadowban"_q),
			st::settingsButtonNoIcon);
		shadowToggle->toggleOn(rpl::single(PowerTools::shadowbanEnabled()));
		shadowToggle->toggledChanges(
		) | rpl::on_next([](bool enabled) {
			PowerTools::setShadowbanEnabled(enabled);
		}, shadowToggle->lifetime());

		::Ui::AddSkip(layout);
		::Ui::AddSubsectionTitle(layout, rpl::single(u"Add Spam Rule"_q));

		const auto patternField = box->addRow(
			object_ptr<::Ui::InputField>(
				box,
				st::defaultInputField,
				::Ui::InputField::Mode::SingleLine,
				rpl::single(u"Keyword or QRegularExpression pattern..."_q)),
			st::boxRowPadding);

		const auto regexCheckbox = box->addRow(
			object_ptr<::Ui::Checkbox>(
				box,
				u"Regular Expression (Regex)"_q,
				false,
				st::defaultCheckbox),
			st::boxRowPadding);

		const auto rulesLayout = std::make_shared<::Ui::VerticalLayout*>(nullptr);
		const auto shadowLayout = std::make_shared<::Ui::VerticalLayout*>(nullptr);
		const auto rebuildAll = std::make_shared<Fn<void()>>();

		::Settings::AddButtonWithIcon(
			layout,
			rpl::single(u"Add Filter Rule"_q),
			st::settingsButtonLight,
			{ &st::menuIconAdd }
		)->setClickedCallback([=] {
			const auto pattern = patternField->getLastText().trimmed();
			if (pattern.isEmpty()) {
				patternField->showError();
				box->showToast(u"Enter a keyword or regex pattern."_q);
				return;
			}
			QString err;
			if (!PowerTools::addSpamFilter(
					pattern,
					regexCheckbox->checked(),
					&err)) {
				patternField->showError();
				box->showToast(err.isEmpty()
					? u"Invalid spam filter rule."_q
					: err);
				return;
			}
			patternField->clear();
			box->showToast(u"Spam filter rule added."_q);
			if (*rebuildAll) {
				(*rebuildAll)();
			}
		});

		::Ui::AddSkip(layout);
		::Ui::AddSubsectionTitle(layout, rpl::single(u"Active Spam Rules"_q));
		*rulesLayout = box->addRow(
			object_ptr<::Ui::VerticalLayout>(box),
			QMargins());

		::Ui::AddSkip(layout);
		::Ui::AddSubsectionTitle(
			layout,
			rpl::single(u"Shadowbanned Peers (Click to Unban)"_q));
		*shadowLayout = box->addRow(
			object_ptr<::Ui::VerticalLayout>(box),
			QMargins());

		*rebuildAll = [=] {
			if (const auto rl = *rulesLayout) {
				rl->clear();
				const auto rules = PowerTools::spamFilters();
				if (rules.empty()) {
					rl->add(
						object_ptr<::Ui::FlatLabel>(
							rl,
							u"No spam filter rules configured."_q,
							st::boxLabel),
						st::boxRowPadding);
				} else {
					for (const auto &rule : rules) {
						const auto title = u"%1 %2"_q.arg(
							rule.isRegex ? u"[Regex]"_q : u"[Keyword]"_q,
							rule.pattern);
						const auto row = ::Settings::AddButtonWithLabel(
							rl,
							rpl::single(title),
							rpl::single(rule.enabled ? u"Active"_q : u"Paused"_q),
							st::settingsButtonNoIcon);
						const auto [toggle, view] = ::Settings::AddSeparatedToggle(
							row,
							st::settingsButtonNoIcon,
							rule.enabled);
						toggle->clicks() | rpl::on_next([=] {
							const auto next = !view->checked();
							PowerTools::setSpamFilterRuleEnabled(rule.id, next);
							view->setChecked(next, anim::type::normal);
						}, toggle->lifetime());
						row->setClickedCallback([=] {
							PowerTools::removeSpamFilter(rule.id);
							box->showToast(u"Removed spam rule."_q);
							(*rebuildAll)();
						});
						row->events(
						) | rpl::on_next([=](not_null<QEvent*> e) {
							if (e->type() != QEvent::ContextMenu) {
								return;
							}
							const auto ce = static_cast<QContextMenuEvent*>(
								e.get());
							e->accept();
							const auto menu = new ::Ui::PopupMenu(
								box.get(),
								st::popupMenuWithIcons);
							menu->deleteOnHide(true);
							menu->addAction(
								rule.enabled ? u"Pause Rule"_q : u"Enable Rule"_q,
								[=] {
									PowerTools::setSpamFilterRuleEnabled(
										rule.id,
										!rule.enabled);
									(*rebuildAll)();
								},
								&st::menuIconEdit);
							menu->addAction(
								u"Delete Rule"_q,
								[=] {
									PowerTools::removeSpamFilter(rule.id);
									(*rebuildAll)();
								},
								&st::menuIconDelete);
							menu->popup(::Ui::PopupMenu::ConstrainToParentScreen(
								menu,
								ce->globalPos()));
						}, row->lifetime());
					}
				}
				if (rl->width() > 0) {
					rl->resizeToWidth(rl->width());
				}
			}

			if (const auto sl = *shadowLayout) {
				sl->clear();
				const auto banned = PowerTools::shadowbannedPeers(accountId);
				if (banned.empty()) {
					sl->add(
						object_ptr<::Ui::FlatLabel>(
							sl,
							u"No shadowbanned peers for this account."_q,
							st::boxLabel),
						st::boxRowPadding);
				} else {
					for (const auto &entry : banned) {
						const auto name = entry.label.isEmpty()
							? u"Peer %1"_q.arg(entry.peerId)
							: entry.label;
						const auto row = ::Settings::AddButtonWithLabel(
							sl,
							rpl::single(name),
							rpl::single(u"Unban"_q),
							st::settingsButtonNoIcon);
						row->setClickedCallback([=] {
							PowerTools::setPeerShadowbanned(
								accountId,
								entry.peerId,
								false);
							box->showToast(u"Removed local shadowban for %1."_q.arg(
								name));
							(*rebuildAll)();
						});
					}
				}
				if (sl->width() > 0) {
					sl->resizeToWidth(sl->width());
				}
			}
		};

		PowerTools::filterRulesChanged(
		) | rpl::on_next([=] {
			crl::on_main(box, [=] {
				(*rebuildAll)();
			});
		}, box->lifetime());

		(*rebuildAll)();
		box->addButton(rpl::single(u"Close"_q), [=] {
			box->closeBox();
		});
	});

	controller->show(std::move(box), ::Ui::LayerOption::KeepOther);
}

void ShowMathEvaluatorBox(
		not_null<Window::SessionController*> controller,
		const QString &initialExpr,
		std::function<void(const QString &)> insertCallback) {
	struct MathState {
		MathEvalResult lastResult;
	};

	auto box = Box([=](not_null<::Ui::GenericBox*> box) {
		const auto state = box->lifetime().make_state<MathState>();
		box->setTitle(rpl::single(u"Math & Expression Evaluator"_q));
		box->setWidth(st::boxWideWidth);

		const auto exprField = box->addRow(
			object_ptr<::Ui::InputField>(
				box,
				st::defaultInputField,
				::Ui::InputField::Mode::SingleLine,
				rpl::single(u"Expression (e.g. (12 + 8) * 3, sqrt(144), 2^10)..."_q),
				initialExpr),
			st::boxRowPadding);
		box->setFocusCallback([=] {
			exprField->setFocusFast();
		});

		::Ui::AddSkip(box->verticalLayout());
		const auto resultLabel = box->addRow(
			object_ptr<::Ui::FlatLabel>(
				box,
				u"Type a math expression above."_q,
				st::boxLabel),
			st::boxRowPadding);
		resultLabel->setSelectable(true);

		const auto evaluateNow = [=] {
			const auto raw = exprField->getLastText().trimmed();
			if (raw.isEmpty()) {
				state->lastResult = {};
				resultLabel->setText(u"Type a math expression above."_q);
				return;
			}
			state->lastResult = PowerTools::evaluateMathExpression(raw);
			if (state->lastResult.ok) {
				resultLabel->setText(u"= %1"_q.arg(state->lastResult.formatted));
			} else {
				resultLabel->setText(state->lastResult.error.isEmpty()
					? u"Invalid expression."_q
					: state->lastResult.error);
			}
		};

		exprField->changes() | rpl::on_next([=] {
			evaluateNow();
		}, box->lifetime());

		evaluateNow();

		box->addLeftButton(rpl::single(u"Copy Result"_q), [=] {
			if (!state->lastResult.ok || state->lastResult.formatted.isEmpty()) {
				box->showToast(u"No valid result to copy."_q);
				return;
			}
			QGuiApplication::clipboard()->setText(state->lastResult.formatted);
			box->showToast(u"Result copied to clipboard."_q);
		});

		if (insertCallback) {
			box->addButton(rpl::single(u"Insert Result"_q), [=] {
				if (!state->lastResult.ok || state->lastResult.formatted.isEmpty()) {
					box->showToast(u"Enter a valid expression first."_q);
					return;
				}
				insertCallback(state->lastResult.formatted);
				box->closeBox();
			});
		}

		box->addButton(rpl::single(u"Close"_q), [=] {
			box->closeBox();
		});
	});

	controller->show(std::move(box), ::Ui::LayerOption::KeepOther);
}

void ShowDeviceModelBox(
		not_null<Window::SessionController*> controller) {
	const auto initialModel = Core::App().settings().customDeviceModel();

	auto box = Box([=](not_null<::Ui::GenericBox*> box) {
		box->setTitle(rpl::single(u"Custom Device Model"_q));
		box->setWidth(st::boxWideWidth);

		const auto modelField = box->addRow(
			object_ptr<::Ui::InputField>(
				box,
				st::defaultInputField,
				::Ui::InputField::Mode::SingleLine,
				rpl::single(u"Device model (empty = system default)..."_q),
				initialModel),
			st::boxRowPadding);
		box->setFocusCallback([=] {
			modelField->setFocusFast();
		});

		const auto layout = box->verticalLayout();
		::Ui::AddSkip(layout);
		::Ui::AddSubsectionTitle(layout, rpl::single(u"Presets"_q));

		::Settings::AddButtonWithIcon(
			layout,
			rpl::single(u"Spark Desktop"_q),
			st::settingsButtonNoIcon
		)->setClickedCallback([=] {
			modelField->setText(u"Spark Desktop"_q);
		});

		::Settings::AddButtonWithIcon(
			layout,
			rpl::single(u"Desktop Workstation"_q),
			st::settingsButtonNoIcon
		)->setClickedCallback([=] {
			modelField->setText(u"Desktop Workstation"_q);
		});

		::Settings::AddButtonWithIcon(
			layout,
			rpl::single(u"Reset to System Default"_q),
			st::settingsButton,
			{ &st::menuIconRestore }
		)->setClickedCallback([=] {
			modelField->setText(QString());
		});

		::Ui::AddSkip(layout);
		::Ui::AddDividerText(
			layout,
			rpl::single(
				u"Saved immediately to client settings. Active sessions keep "
				u"their reported device model until reconnect or a new login."_q));

		box->addButton(rpl::single(u"Save"_q), [=] {
			Core::App().settings().setCustomDeviceModel(
				modelField->getLastText().trimmed());
			Core::App().saveSettingsDelayed();
			box->showToast(
				u"Device model saved (applies on reconnect or new login)."_q);
			box->closeBox();
		});

		box->addButton(rpl::single(u"Cancel"_q), [=] {
			box->closeBox();
		});
	});

	controller->show(std::move(box), ::Ui::LayerOption::KeepOther);
}

void ShowBackupRestoreBox(
		not_null<Window::SessionController*> controller) {
	PowerTools::ensureLoaded();
	const auto accountId = AccountIdForController(controller);

	auto box = Box([=](not_null<::Ui::GenericBox*> box) {
		box->setTitle(rpl::single(u"Spark Backup & Restore"_q));
		box->setWidth(st::boxWideWidth);

		const auto layout = box->verticalLayout();
		::Ui::AddSkip(layout);
		::Ui::AddSubsectionTitle(layout, rpl::single(u"Local Data Backup"_q));

		const auto statusLabel = box->addRow(
			object_ptr<::Ui::FlatLabel>(
				box,
				u"Export or restore Spark settings, local bookmarks, sticky "
				u"notes, spam rules, shadowbans, and pending reminders."_q,
				st::boxLabel),
			st::boxRowPadding);

		::Ui::AddSkip(layout);

		::Settings::AddButtonWithIcon(
			layout,
			rpl::single(u"Export Backup (.sparkbackup.json)..."_q),
			st::settingsButtonLight,
			{ &st::menuIconSaveImage }
		)->setClickedCallback([=] {
			::FileDialog::GetWritePath(
				QPointer<QWidget>(box.get()),
				u"Export Spark Backup"_q,
				u"Spark Backup (*.sparkbackup.json);;JSON (*.json);;"_q
					+ ::FileDialog::AllFilesFilter(),
				filedialogDefaultName(
					u"spark_backup"_q,
					u".sparkbackup.json"_q),
				crl::guard(box, [=](QString &&path) {
					if (path.isEmpty()) {
						return;
					}
					const auto jsonBytes = PowerTools::exportBackupJson(accountId);
					QString err;
					if (WriteBytesAtomically(path, jsonBytes, &err)) {
						const auto name = QFileInfo(path).fileName();
						statusLabel->setText(u"Exported backup to %1."_q.arg(name));
						box->showToast(u"Backup exported to %1."_q.arg(name));
					} else {
						statusLabel->setText(
							u"Export failed: %1"_q.arg(err));
						box->showToast(u"Failed to write backup file."_q);
					}
				}));
		});

		::Settings::AddButtonWithIcon(
			layout,
			rpl::single(u"Import Backup (.sparkbackup.json)..."_q),
			st::settingsButton,
			{ &st::menuIconRestore }
		)->setClickedCallback([=] {
			::FileDialog::GetOpenPath(
				QPointer<QWidget>(box.get()),
				u"Import Spark Backup"_q,
				u"Spark Backup (*.sparkbackup.json);;JSON (*.json);;"_q
					+ ::FileDialog::AllFilesFilter(),
				crl::guard(box, [=](::FileDialog::OpenResult &&result) {
					QByteArray bytes = result.remoteContent;
					if (bytes.isEmpty()
						&& !result.paths.isEmpty()
						&& !result.paths.front().isEmpty()) {
						QFile file(result.paths.front());
						if (file.open(QIODevice::ReadOnly)) {
							bytes = file.readAll();
						}
					}
					if (bytes.isEmpty()) {
						box->showToast(u"Selected backup file is empty."_q);
						return;
					}
					QString summary;
					if (PowerTools::importBackupJson(bytes, accountId, &summary)) {
						const auto msg = summary.isEmpty()
							? u"Backup imported successfully."_q
							: summary;
						statusLabel->setText(msg);
						box->showToast(msg);
					} else {
						const auto err = summary.isEmpty()
							? u"Invalid or corrupted backup file."_q
							: summary;
						statusLabel->setText(err);
						box->showToast(err);
					}
				}));
		});

		::Ui::AddSkip(layout);
		::Ui::AddDividerText(
			layout,
			rpl::single(
				u"Backups contain only Spark local preferences and metadata "
				u"— never Telegram auth keys, passcodes, or API credentials."_q));

		box->addButton(rpl::single(u"Close"_q), [=] {
			box->closeBox();
		});
	});

	controller->show(std::move(box), ::Ui::LayerOption::KeepOther);
}

void ShowExportChatArchiveBox(
		not_null<Window::SessionController*> controller,
		not_null<PeerData*> peer) {
	const auto accountId = AccountIdForController(controller);
	const auto peerId = static_cast<PeerId>(peer->id.value);
	const auto peerName = peer->name();
	auto &session = controller->session();

	StorageQueue::instance().flush();
	const auto history = session.data().history(peer);

	std::vector<ExportMessage> messages;
	std::set<MsgId> seenIds;
	int loadedCount = 0;

	for (const auto &block : history->blocks) {
		for (const auto &element : block->messages) {
			const auto item = element->data();
			const auto id = static_cast<MsgId>(item->id.bare);
			if (id <= 0 || !seenIds.insert(id).second) {
				continue;
			}
			++loadedCount;
			messages.push_back(ExportMessage{
				.msgId = id,
				.date = item->date(),
				.senderName = item->from()->name(),
				.text = DescribeItemTextForArchive(item),
				.deleted = item->sparkDeleted(),
				.outgoing = item->out(),
			});
		}
	}

	auto deletedRecords = Storage::deletedInRange(
		accountId,
		peerId,
		kNoTopic,
		MessageIdRange{ 0, (std::numeric_limits<MsgId>::max)() });
	if (peer->isForum()) {
		deletedRecords = Storage::allDeletedFor(accountId, peerId);
	}

	int deletedAddedCount = 0;
	for (const auto &rec : deletedRecords) {
		if (!seenIds.insert(rec.snapshot.msgId).second) {
			continue;
		}
		++deletedAddedCount;
		QString senderName;
		if (rec.snapshot.senderId != 0) {
			if (const auto senderPeer = session.data().peerLoaded(
					ToTdPeerId(rec.snapshot.senderId))) {
				senderName = senderPeer->name();
			} else {
				senderName = u"User %1"_q.arg(rec.snapshot.senderId);
			}
		} else {
			senderName = peerName;
		}
		auto text = rec.snapshot.textPlain;
		if (text.isEmpty() && !rec.snapshot.mediaPath.isEmpty()) {
			text = u"[Deleted Media: %1]"_q.arg(
				QFileInfo(rec.snapshot.mediaPath).fileName());
		}
		messages.push_back(ExportMessage{
			.msgId = rec.snapshot.msgId,
			.date = rec.snapshot.date,
			.senderName = senderName,
			.text = std::move(text),
			.deleted = true,
			.outgoing = false,
		});
	}

	std::sort(
		messages.begin(),
		messages.end(),
		[](const ExportMessage &a, const ExportMessage &b) {
			if (a.date != b.date) {
				return a.date < b.date;
			}
			return a.msgId < b.msgId;
		});

	const auto sharedMessages = std::make_shared<std::vector<ExportMessage>>(
		std::move(messages));

	auto box = Box([=](not_null<::Ui::GenericBox*> box) {
		const auto format = box->lifetime().make_state<ExportFormat>(
			ExportFormat::Html);

		box->setTitle(rpl::single(u"Export Chat Archive · %1"_q.arg(peerName)));
		box->setWidth(st::boxWideWidth);

		const auto layout = box->verticalLayout();
		::Ui::AddSkip(layout);
		::Ui::AddSubsectionTitle(layout, rpl::single(u"Archive Scope"_q));

		box->addRow(
			object_ptr<::Ui::FlatLabel>(
				box,
				u"Ready to export %1 loaded message(s) plus %2 archived "
				u"deleted message(s) (%3 total)."_q.arg(
					QString::number(loadedCount),
					QString::number(deletedAddedCount),
					QString::number(sharedMessages->size())),
				st::boxLabel),
			st::boxRowPadding);

		::Ui::AddSkip(layout);
		::Ui::AddSubsectionTitle(layout, rpl::single(u"Output Format"_q));

		const auto group = std::make_shared<::Ui::RadioenumGroup<ExportFormat>>(
			*format);
		box->addRow(
			object_ptr<::Ui::Radioenum<ExportFormat>>(
				box,
				group,
				ExportFormat::Html,
				u"Searchable Dark-Mode HTML (.html)"_q,
				st::defaultCheckbox),
			st::boxRowPadding);
		box->addRow(
			object_ptr<::Ui::Radioenum<ExportFormat>>(
				box,
				group,
				ExportFormat::Json,
				u"Structured JSON (.json)"_q,
				st::defaultCheckbox),
			st::boxRowPadding);
		group->setChangedCallback([=](ExportFormat next) {
			*format = next;
		});

		box->addButton(rpl::single(u"Export..."_q), [=] {
			const auto isHtml = (*format == ExportFormat::Html);
			const auto ext = isHtml ? u".html"_q : u".json"_q;
			const auto filter = isHtml
				? u"HTML Archive (*.html);;"_q + ::FileDialog::AllFilesFilter()
				: u"JSON Archive (*.json);;"_q + ::FileDialog::AllFilesFilter();
			::FileDialog::GetWritePath(
				QPointer<QWidget>(box.get()),
				u"Export Chat Archive"_q,
				filter,
				filedialogDefaultName(u"spark_chat_archive"_q, ext),
				crl::guard(box, [=](QString &&path) {
					if (path.isEmpty()) {
						return;
					}
					const auto bytes = isHtml
						? BuildDarkModeArchiveHtml(
							peerName,
							peerId,
							*sharedMessages).toUtf8()
						: BuildArchiveJsonBytes(
							peerName,
							peerId,
							*sharedMessages);
					QString err;
					if (WriteBytesAtomically(path, bytes, &err)) {
						box->showToast(u"Exported %1 messages to %2."_q.arg(
							QString::number(sharedMessages->size()),
							QFileInfo(path).fileName()));
						box->closeBox();
					} else {
						box->showToast(u"Export failed: %1"_q.arg(err));
					}
				}));
		});

		box->addButton(rpl::single(u"Close"_q), [=] {
			box->closeBox();
		});
	});

	controller->show(std::move(box), ::Ui::LayerOption::KeepOther);
}

void SaveOrResendProtectedItemLocally(
		not_null<Window::SessionController*> controller,
		not_null<HistoryItem*> item,
		bool resendToCurrentChat) {
	auto &session = controller->session();
	const auto weakCtrl = base::make_weak(controller.get());

	const auto sourceHistory = item->history();
	const auto sendToCurrent = ::Data::CanSendAnything(sourceHistory->peer);
	const auto targetHistory = sendToCurrent
		? sourceHistory
		: session.data().history(session.user());

	auto makeAction = [&] {
		auto action = Api::SendAction(targetHistory);
		action.clearDraft = false;
		return action;
	};

	const auto media = item->media();
	if (media) {
		if (const auto photo = media->photo()) {
			const auto photoMedia = photo->createMediaView();
			const auto large = photoMedia
				? photoMedia->image(Data::PhotoSize::Large)
				: nullptr;
			if (!photoMedia || !photoMedia->loaded() || !large || large->isNull()) {
				photo->load(item->fullId());
				controller->showToast(
					u"Downloading photo to local cache — try again in a moment."_q);
				return;
			}
			if (!resendToCurrentChat) {
				const auto largeImg = large->original();
				::FileDialog::GetWritePath(
					Core::App().getFileDialogParent(),
					u"Save Protected Photo"_q,
					u"PNG Image (*.png);;JPEG Image (*.jpg);;"_q
						+ ::FileDialog::AllFilesFilter(),
					filedialogDefaultName(u"spark_protected_photo"_q, u".png"_q),
					crl::guard(&session, [=](QString &&path) {
						if (path.isEmpty()) {
							return;
						}
						const auto saved = photoMedia->saveToFile(path)
							|| largeImg.save(path);
						if (const auto ctrl = weakCtrl.get()) {
							ctrl->showToast(saved
								? u"Saved photo to %1."_q.arg(
									QFileInfo(path).fileName())
								: u"Failed to save photo."_q);
						}
					}));
				return;
			}
			auto list = ::Storage::PrepareMediaFromImage(
				large->original(),
				photoMedia->imageBytes(Data::PhotoSize::Large),
				st::sendMediaPreviewSize);
			if (list.files.empty()) {
				controller->showToast(u"Could not prepare local photo copy."_q);
				return;
			}
			const auto captionText = item->originalText().text;
			if (!captionText.isEmpty()) {
				list.files.front().caption = TextWithTags{ captionText };
			}
			list.files.front().sendLargePhotos = true;
			session.api().sendFiles(
				std::move(list),
				SendMediaType::Photo,
				nullptr,
				makeAction());
			controller->showToast(sendToCurrent
				? u"Re-uploaded photo locally to chat."_q
				: u"Saved local photo copy to Saved Messages."_q);
			return;
		}

		if (const auto doc = media->document()) {
			const auto docMedia = doc->createMediaView();
			const auto localPath = doc->filepath(true);
			const auto cachedBytes = docMedia ? docMedia->bytes() : QByteArray();
			const auto hasFile = !localPath.isEmpty()
				&& QFileInfo::exists(localPath);
			const auto hasBytes = !cachedBytes.isEmpty();

			if (!resendToCurrentChat) {
				if (!hasFile && !hasBytes) {
					doc->save(item->fullId(), QString());
					controller->showToast(
						u"Downloading media to local cache — try again in a moment."_q);
					return;
				}
				const auto suggested = doc->filename().isEmpty()
					? u"spark_protected_file"_q
					: doc->filename();
				::FileDialog::GetWritePath(
					Core::App().getFileDialogParent(),
					u"Save Protected Media"_q,
					::FileDialog::AllFilesFilter(),
					filedialogDefaultName(suggested, QString()),
					crl::guard(&session, [=](QString &&path) {
						if (path.isEmpty()) {
							return;
						}
						bool ok = false;
						if (hasBytes) {
							ok = WriteBytesAtomically(path, cachedBytes);
						} else if (hasFile) {
							QFile::remove(path);
							ok = QFile::copy(localPath, path);
						}
						if (const auto ctrl = weakCtrl.get()) {
							ctrl->showToast(ok
								? u"Saved media to %1."_q.arg(
									QFileInfo(path).fileName())
								: u"Failed to save media."_q);
						}
					}));
				return;
			}

			if (!hasFile && !hasBytes) {
				doc->save(item->fullId(), QString());
				controller->showToast(
					u"Downloading media to local cache — try again in a moment."_q);
				return;
			}

			::Ui::PreparedList list;
			if (hasFile) {
				list = ::Storage::PrepareMediaList(
					QStringList{ localPath },
					st::sendMediaPreviewSize,
					session.premium());
			} else {
				::Ui::PreparedFile file{ QString() };
				file.content = cachedBytes;
				file.size = cachedBytes.size();
				file.displayName = doc->filename();
				::Storage::PrepareDetails(
					file,
					st::sendMediaPreviewSize,
					PhotoData::SideLimit());
				list.files.push_back(std::move(file));
			}

			if (list.error != ::Ui::PreparedList::Error::None
				|| list.files.empty()) {
				controller->showToast(u"Could not prepare local media copy."_q);
				return;
			}
			const auto captionText = item->originalText().text;
			if (!captionText.isEmpty()) {
				list.files.front().caption = TextWithTags{ captionText };
			}
			const auto sendType = doc->isVoiceMessage()
				? SendMediaType::Audio
				: doc->isVideoMessage()
				? SendMediaType::Round
				: SendMediaType::File;
			session.api().sendFiles(
				std::move(list),
				sendType,
				nullptr,
				makeAction());
			controller->showToast(sendToCurrent
				? u"Re-uploaded media locally to chat."_q
				: u"Saved local media copy to Saved Messages."_q);
			return;
		}
	}

	const auto text = item->originalText().text;
	if (text.isEmpty()) {
		controller->showToast(
			u"This message has no text or supported cached media."_q);
		return;
	}
	if (!resendToCurrentChat) {
		QGuiApplication::clipboard()->setText(text);
		controller->showToast(u"Protected message text copied locally."_q);
		return;
	}

	auto msg = Api::MessageToSend(makeAction());
	msg.textWithTags = TextWithTags{ text };
	session.api().sendMessage(std::move(msg));
	controller->showToast(sendToCurrent
		? u"Re-sent text locally to chat."_q
		: u"Saved text copy to Saved Messages."_q);
}

} // namespace Spark::Ui

#endif // SPARK_DESKTOP_BUILD
