// Spark Desktop - Native Telegram UI boxes for Power Tools & Productivity.
#include "spark/ui/spark_power_boxes.h"

#if defined(SPARK_DESKTOP_BUILD)

#include "spark/features/spark_nextgen.h"
#include "spark/features/spark_power_tools.h"
#include "spark/spark_i18n.h"
#include "spark/spark_settings.h"
#include "spark/storage/spark_database.h"

#include "api/api_common.h"
#include "api/api_sending.h"
#include "apiwrap.h"
#include "base/call_delayed.h"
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
#include "data/data_types.h"
#include "data/data_user.h"
#include "history/history.h"
#include "history/history_inner_widget.h"
#include "history/history_item.h"
#include "history/view/history_view_element.h"
#include "history/view/history_view_list_widget.h"
#include "main/main_session.h"
#include "settings/settings_common.h"
#include "spark/ui/spark_theme_studio.h"
#include "storage/localimageloader.h"
#include "storage/storage_media_prepare.h"
#include "ui/abstract_button.h"
#include "ui/boxes/confirm_box.h"
#include "ui/chat/attach/attach_prepare.h"
#include "ui/chat/chat_style.h"
#include "ui/chat/chat_theme.h"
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
#include "spark/ui/spark_ui_helpers.h"
#include "ui/widgets/labels.h"
#include "ui/widgets/popup_menu.h"
#include "ui/wrap/vertical_layout.h"
#include "window/section_widget.h"
#include "window/window_controller.h"
#include "window/window_session_controller.h"
#include "styles/style_boxes.h"
#include "styles/style_chat.h"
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
#include <QtGui/QAbstractTextDocumentLayout>
#include <QtGui/QTextDocument>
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
	TextWithEntities richText;
	QString replyAuthor;
	QString replySnippet;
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
		return Spark::Tr(
			"Unknown time",
			"Неизвестное время",
			"Unbekannte Zeit");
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

[[nodiscard]] QString BuildRichShotHtml(
		const TextWithEntities &rich,
		const QColor &bodyColor,
		const QColor &accentColor,
		const QColor &codeBgColor) {
	const auto &src = rich.text;
	if (src.isEmpty()) {
		return QString();
	}
	struct Boundary {
		int pos = 0;
		bool isOpen = false;
		int order = 0;
		QString tag;
	};
	std::vector<Boundary> events;
	events.reserve(rich.entities.size() * 2);
	int order = 0;
	const auto accentHex = accentColor.name();
	const auto codeBgCss = QStringLiteral("rgba(%1,%2,%3,%4)")
		.arg(codeBgColor.red())
		.arg(codeBgColor.green())
		.arg(codeBgColor.blue())
		.arg(QString::number(codeBgColor.alphaF(), 'f', 2));
	for (const auto &ent : rich.entities) {
		const int start = std::clamp(int(ent.offset()), 0, int(src.size()));
		const int end = std::clamp(int(ent.offset() + ent.length()), start, int(src.size()));
		if (end <= start) {
			continue;
		}
		QString openTag;
		QString closeTag;
		switch (ent.type()) {
		case EntityType::Bold:
			openTag = QStringLiteral("<b>");
			closeTag = QStringLiteral("</b>");
			break;
		case EntityType::Italic:
			openTag = QStringLiteral("<i>");
			closeTag = QStringLiteral("</i>");
			break;
		case EntityType::Underline:
			openTag = QStringLiteral("<u>");
			closeTag = QStringLiteral("</u>");
			break;
		case EntityType::StrikeOut:
			openTag = QStringLiteral("<s>");
			closeTag = QStringLiteral("</s>");
			break;
		case EntityType::Code:
		case EntityType::Pre:
			openTag = QStringLiteral(
				"<span style=\"font-family:Consolas,'Cascadia Mono',monospace;"
				"background:%1;padding:1px 3px;\">").arg(codeBgCss);
			closeTag = QStringLiteral("</span>");
			break;
		case EntityType::Url:
		case EntityType::CustomUrl:
		case EntityType::Mention:
		case EntityType::MentionName:
		case EntityType::Hashtag:
		case EntityType::BotCommand:
			openTag = QStringLiteral("<span style=\"color:%1;\">").arg(accentHex);
			closeTag = QStringLiteral("</span>");
			break;
		default:
			break;
		}
		if (!openTag.isEmpty()) {
			events.push_back({ start, true, order, openTag });
			events.push_back({ end, false, order, closeTag });
			++order;
		}
	}
	std::sort(events.begin(), events.end(), [](const Boundary &a, const Boundary &b) {
		if (a.pos != b.pos) {
			return a.pos < b.pos;
		}
		if (a.isOpen != b.isOpen) {
			return !a.isOpen; // close tags before open tags at same offset
		}
		return a.isOpen ? (a.order < b.order) : (a.order > b.order);
	});
	QString html = QStringLiteral(
		"<div style=\"color:%1;white-space:pre-wrap;\">").arg(bodyColor.name());
	int cursor = 0;
	std::size_t evIdx = 0;
	while (cursor <= src.size()) {
		while (evIdx < events.size() && events[evIdx].pos == cursor) {
			html += events[evIdx].tag;
			++evIdx;
		}
		if (cursor == src.size()) {
			break;
		}
		const int nextPos = (evIdx < events.size()) ? events[evIdx].pos : int(src.size());
		QString chunk = src.mid(cursor, nextPos - cursor).toHtmlEscaped();
		chunk.replace(QLatin1Char('\n'), QStringLiteral("<br/>"));
		html += chunk;
		cursor = nextPos;
	}
	html += QStringLiteral("</div>");
	return html;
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
	const QFontMetricsF metaFm(metaFont);

	QColor cardBg;
	QColor cardBorder;
	QColor bodyText;
	QColor subText;
	QColor codeBg;
	QColor replyBg;

	switch (style) {
	case ShotStyle::MidnightAurora:
		cardBg = QColor(22, 31, 52, 236);
		cardBorder = QColor(129, 140, 248, 70);
		bodyText = QColor(248, 250, 252);
		subText = QColor(148, 163, 184);
		codeBg = QColor(129, 140, 248, 45);
		replyBg = QColor(129, 140, 248, 28);
		break;
	case ShotStyle::TelegramTheme:
		cardBg = st::windowBg->c;
		cardBorder = st::windowSubTextFg->c;
		cardBorder.setAlpha(45);
		bodyText = st::windowFg->c;
		subText = st::windowSubTextFg->c;
		codeBg = st::windowActiveTextFg->c;
		codeBg.setAlpha(28);
		replyBg = st::windowActiveTextFg->c;
		replyBg.setAlpha(20);
		break;
	case ShotStyle::MinimalSlate:
		cardBg = QColor(255, 255, 255, 246);
		cardBorder = QColor(203, 213, 225);
		bodyText = QColor(15, 23, 42);
		subText = QColor(100, 116, 139);
		codeBg = QColor(15, 23, 42, 18);
		replyBg = QColor(37, 99, 235, 16);
		break;
	}

	struct CardLayout {
		int cardHeight = 0;
		int headerHeight = 0;
		int replyHeight = 0;
		int photoHeight = 0;
		int photoWidth = 0;
		int textHeight = 0;
		int footerHeight = 0;
		QImage photo;
		QString text;
		QString richHtml;
		QString replyAuthor;
		QString replySnippet;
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
		cl.replyAuthor = entry.replyAuthor;
		cl.replySnippet = entry.replySnippet;
		auto rich = entry.richText;
		if (cl.text.isEmpty() && cl.photo.isNull()) {
			cl.text = Spark::Tr(
				"[Message]",
				"[Сообщение]",
				"[Nachricht]");
			rich = TextWithEntities{ cl.text };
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

		if (!cl.replyAuthor.isEmpty() || !cl.replySnippet.isEmpty()) {
			cl.replyHeight = static_cast<int>(std::ceil(metaFm.height() * 2.0)) + 14;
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
			cl.richHtml = BuildRichShotHtml(
				rich.text.isEmpty() ? TextWithEntities{ cl.text } : rich,
				bodyText,
				SenderAccentColor(entry.from, style),
				codeBg);
			QTextDocument measureDoc;
			measureDoc.setDocumentMargin(0.0);
			measureDoc.setDefaultFont(bodyFont);
			QTextOption opt(Qt::AlignLeft | Qt::AlignTop);
			opt.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
			measureDoc.setDefaultTextOption(opt);
			measureDoc.setTextWidth(innerWidth);
			measureDoc.setHtml(cl.richHtml);
			cl.textHeight = static_cast<int>(std::ceil(measureDoc.size().height()));
		}

		if (showTimestamp && !cl.timestamp.isEmpty()) {
			cl.footerHeight = static_cast<int>(
				std::ceil(metaFm.height())) + 4;
		}

		int bodySum = cl.headerHeight;
		if (cl.replyHeight > 0) {
			bodySum += cl.replyHeight + 8;
		}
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

	switch (style) {
	case ShotStyle::MidnightAurora: {
		QLinearGradient grad(outerRect.topLeft(), outerRect.bottomRight());
		grad.setColorAt(0.0, QColor(15, 23, 42));
		grad.setColorAt(0.55, QColor(30, 27, 75));
		grad.setColorAt(1.0, QColor(15, 45, 76));
		p.fillRect(outerRect, grad);
		break;
	}
	case ShotStyle::TelegramTheme: {
		const auto baseBg = st::windowBg->c;
		const auto altBg = st::windowBgOver->c;
		QLinearGradient grad(outerRect.topLeft(), outerRect.bottomRight());
		grad.setColorAt(0.0, altBg);
		grad.setColorAt(1.0, baseBg.darker(108));
		p.fillRect(outerRect, grad);
		break;
	}
	case ShotStyle::MinimalSlate: {
		QLinearGradient grad(outerRect.topLeft(), outerRect.bottomRight());
		grad.setColorAt(0.0, QColor(241, 245, 249));
		grad.setColorAt(1.0, QColor(226, 232, 240));
		p.fillRect(outerRect, grad);
		break;
	}
	}

	int y = kOuterPad;
	for (std::size_t i = 0; i < items.size(); ++i) {
		auto &entry = items[i];
		const auto &cl = layouts[i];
		const auto accent = SenderAccentColor(entry.from, style);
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
			p.setPen(accent);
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

		if (cl.replyHeight > 0) {
			const QRectF rRect(textX, curY, innerWidth, cl.replyHeight);
			QPainterPath rPath;
			rPath.addRoundedRect(rRect, 8.0, 8.0);
			p.fillPath(rPath, replyBg);
			p.fillRect(QRectF(textX, curY + 3, 3.0, cl.replyHeight - 6), accent);
			auto replyAuthorFont = metaFont;
			replyAuthorFont.setWeight(QFont::DemiBold);
			p.setFont(replyAuthorFont);
			p.setPen(accent);
			const auto rTextW = (std::max)(20, innerWidth - 16);
			p.drawText(
				QRectF(textX + 10, curY + 5, rTextW, metaFm.height() + 2),
				Qt::AlignLeft | Qt::AlignTop,
				QFontMetricsF(replyAuthorFont).elidedText(cl.replyAuthor, Qt::ElideRight, rTextW));
			p.setFont(metaFont);
			p.setPen(subText);
			p.drawText(
				QRectF(textX + 10, curY + 7 + metaFm.height(), rTextW, metaFm.height() + 2),
				Qt::AlignLeft | Qt::AlignTop,
				metaFm.elidedText(cl.replySnippet, Qt::ElideRight, rTextW));
			curY += cl.replyHeight + 8;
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

		if (!cl.richHtml.isEmpty() && cl.textHeight > 0) {
			QTextDocument doc;
			doc.setDocumentMargin(0.0);
			doc.setDefaultFont(bodyFont);
			QTextOption opt(Qt::AlignLeft | Qt::AlignTop);
			opt.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
			doc.setDefaultTextOption(opt);
			doc.setTextWidth(innerWidth);
			doc.setHtml(cl.richHtml);
			p.save();
			p.translate(textX, curY);
			doc.drawContents(&p, QRectF(0, 0, innerWidth, cl.textHeight + 4));
			p.restore();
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
	const auto htmlLang = Spark::Tr("en", "ru", "de").toHtmlEscaped();
	const auto archiveTitlePrefix = Spark::Tr(
		"Spark Archive",
		"Архив Spark",
		"Spark-Archiv").toHtmlEscaped();
	const auto peerIdLabel = Spark::Tr(
		"Peer ID:",
		"ID чата:",
		"Chat-ID:").toHtmlEscaped();
	const auto searchPlaceholder = Spark::Tr(
		"Filter messages or senders...",
		"Фильтр по сообщениям или отправителям...",
		"Nachrichten oder Absender filtern...").toHtmlEscaped();

	QJsonObject uiStrings;
	uiStrings.insert(
		u"unknown"_q,
		Spark::Tr("Unknown", "Неизвестно", "Unbekannt"));
	uiStrings.insert(
		u"deleted"_q,
		Spark::Tr("[Deleted]", "[Удалено]", "[Gelöscht]"));
	uiStrings.insert(
		u"messages"_q,
		Spark::Tr("messages", "сообщений", "Nachrichten"));
	const auto uiStringsJson = QString::fromUtf8(
		QJsonDocument(uiStrings).toJson(QJsonDocument::Compact))
		.replace(u"</"_q, u"<\\/"_q);

	return uR"html(<!DOCTYPE html>
<html lang=")html"_q
		+ htmlLang
		+ uR"html(">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>)html"_q
		+ archiveTitlePrefix
		+ u" — "_q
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
    <div class="meta">)html"_q
		+ peerIdLabel
		+ u" "_q
		+ QString::number(peerId)
		+ uR"html( · <span id="count"></span></div>
  </div>
  <input id="q" type="search" placeholder=")html"_q
		+ searchPlaceholder
		+ uR"html(" autocomplete="off">
</header>
<main id="list"></main>
<script>
const DATA = )html"_q
		+ jsonPayload
		+ uR"html(;
const STR = )html"_q
		+ uiStringsJson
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
    sender.textContent = m.sender || STR.unknown;
    left.appendChild(sender);
    if (m.deleted) {
      const b = document.createElement('span');
      b.className = 'badge';
      b.textContent = STR.deleted;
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
  countEl.textContent = shown + ' / ' + DATA.length + ' ' + STR.messages;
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
			return text.isEmpty()
				? Spark::Tr("[Photo]", "[Фото]", "[Foto]")
				: Spark::Tr(
					"[Photo] %1",
					"[Фото] %1",
					"[Foto] %1").arg(text);
		}
		if (const auto doc = media->document()) {
			const auto name = doc->filename().isEmpty()
				? Spark::Tr("Document", "Документ", "Dokument")
				: doc->filename();
			return text.isEmpty()
				? Spark::Tr(
					"[File: %1]",
					"[Файл: %1]",
					"[Datei: %1]").arg(name)
				: Spark::Tr(
					"[File: %1] %2",
					"[Файл: %1] %2",
					"[Datei: %1] %2").arg(name, text);
		}
	}
	return text;
}

[[nodiscard]] QImage CaptureClientMessageShot(
		not_null<Window::SessionController*> controller,
		const std::vector<not_null<HistoryItem*>> &items,
		bool includeBackground,
		bool roundedCorners) {
	if (items.empty()) {
		return {};
	}

	HistoryInner *matchedInner = nullptr;
	HistoryView::ListWidget *matchedList = nullptr;
	if (const auto body = controller->widget()->bodyWidget()) {
		for (auto *w : body->findChildren<QWidget*>()) {
			if (!matchedInner) {
				if (auto *inner = dynamic_cast<HistoryInner*>(w)) {
					if (inner->viewByItem(items.front())) {
						matchedInner = inner;
						break;
					}
				}
			}
			if (!matchedList) {
				if (auto *list = dynamic_cast<HistoryView::ListWidget*>(w)) {
					if (list->viewByPosition(items.front()->position())) {
						matchedList = list;
					}
				}
			}
		}
	}

	struct ResolvedRow {
		not_null<HistoryItem*> item;
		not_null<HistoryView::Element*> view;
		int yInInner = -1;
	};
	std::vector<ResolvedRow> rows;
	rows.reserve(items.size());
	for (const auto &item : items) {
		HistoryView::Element *view = nullptr;
		int yInInner = -1;
		if (matchedInner) {
			view = matchedInner->viewByItem(item);
			yInInner = matchedInner->itemTop(item);
		} else if (matchedList) {
			view = matchedList->viewByPosition(item->position());
		}
		if (!view) {
			view = item->mainView();
		}
		if (view && view->height() > 0) {
			rows.push_back({ item, not_null<HistoryView::Element*>(view), yInInner });
		}
	}
	if (rows.empty()) {
		return {};
	}

	const auto chatTheme = matchedInner
		? matchedInner->theme().get()
		: (matchedList
			? matchedList->delegate()->listChatTheme().get()
			: controller->defaultChatTheme().get());
	const int canvasW = matchedInner
		? matchedInner->width()
		: (matchedList
			? matchedList->width()
			: std::max(style::ConvertScale(560), rows.front().view->width()));
	if (canvasW <= 0) {
		return {};
	}

	// Stack the selected message views cleanly and compute their exact tight bounding rect.
	std::vector<int> rowOffsets;
	rowOffsets.reserve(rows.size());
	int totalH = 0;
	int minX = canvasW;
	int maxX = 0;
	int minY = std::numeric_limits<int>::max();
	int maxY = 0;
	const bool singleItem = (rows.size() == 1);

	for (size_t i = 0; i < rows.size(); ++i) {
		const auto view = rows[i].view;
		const int h = view->height();
		rowOffsets.push_back(totalH);

		const int skipDateTop = singleItem ? std::max(0, view->displayedDateHeight()) : 0;
		const QRect g = view->innerGeometry();
		if (g.isValid() && !g.isEmpty()) {
			minX = std::min(minX, g.left());
			maxX = std::max(maxX, g.right() + 1);
			minY = std::min(minY, totalH + std::max(skipDateTop, std::min(g.top(), view->marginTop())));
		} else {
			minX = 0;
			maxX = canvasW;
			minY = std::min(minY, totalH + skipDateTop);
		}
		maxY = std::max(maxY, totalH + h);

		const bool needsAvatar = view->hasFromPhoto()
			&& (view->displayFromPhoto()
				|| (i + 1 == rows.size())
				|| (rows[i + 1].item->displayFrom() != rows[i].item->displayFrom()));
		if (needsAvatar && rows[i].item->displayFrom()) {
			minX = std::min(minX, st::historyPhotoLeft);
		}

		totalH += h;
	}

	if (minX >= maxX || minY >= maxY) {
		minX = 0;
		maxX = canvasW;
		minY = 0;
		maxY = totalH;
	}

	const int padX = style::ConvertScale(includeBackground ? 20 : 12);
	const int padY = style::ConvertScale(includeBackground ? 18 : 10);
	const int cropLeft = std::max(0, minX - padX);
	const int cropRight = std::min(canvasW, maxX + padX);
	const int cropTop = std::max(0, minY - padY);
	const int cropBottom = std::min(totalH, maxY + padY);
	const int cropW = std::max(style::ConvertScale(120), cropRight - cropLeft);
	const int cropH = std::max(style::ConvertScale(48), cropBottom - cropTop);

	const auto dpr = style::DevicePixelRatio();
	QImage image(
		cropW * dpr,
		cropH * dpr,
		QImage::Format_ARGB32_Premultiplied);
	image.setDevicePixelRatio(dpr);
	image.fill(Qt::transparent);

	Painter p(&image);
	p.setRenderHint(QPainter::Antialiasing, true);
	p.setRenderHint(QPainter::SmoothPixmapTransform, true);

	if (roundedCorners && includeBackground) {
		QPainterPath clipPath;
		const qreal r = style::ConvertScale(14);
		clipPath.addRoundedRect(QRectF(0, 0, cropW, cropH), r, r);
		p.setClipPath(clipPath);
	}

	if (includeBackground) {
		bool paintedLiveWallpaper = false;
		if (Spark::ThemeStudio::hasActiveWallpaper()) {
			if (matchedInner && rows.front().yInInner >= 0) {
				const QRect innerRect(
					cropLeft,
					rows.front().yInInner + cropTop,
					cropW,
					cropH);
				const auto topWin = matchedInner->window();
				const auto winPt = topWin
					? matchedInner->mapTo(topWin, innerRect.topLeft())
					: QPoint(-1, -1);
				if (topWin
					&& winPt.x() >= 0
					&& winPt.y() >= 0
					&& winPt.x() + cropW <= topWin->width()
					&& winPt.y() + cropH <= topWin->height()) {
					p.save();
					p.translate(-innerRect.topLeft());
					paintedLiveWallpaper = Spark::ThemeStudio::paintBehindWidget(
						p,
						matchedInner,
						innerRect,
						st::windowBg->c,
						true,
						Spark::ThemeSurfaceKind::Chat);
					p.restore();
				}
			}
			if (!paintedLiveWallpaper) {
				const auto pix = Spark::WallpaperEngine::acquireWindowPixmap(
					QSize(std::max(cropW, canvasW), std::max(cropH, style::ConvertScale(420))),
					dpr);
				if (!pix.isNull()) {
					const auto pixDpr = std::max(pix.devicePixelRatio(), 1.0);
					const QRectF src(
						0,
						0,
						std::min<qreal>(pix.width(), cropW * pixDpr),
						std::min<qreal>(pix.height(), cropH * pixDpr));
					p.drawPixmap(QRectF(0, 0, cropW, cropH), pix, src);
					paintedLiveWallpaper = true;
				}
			}
		}
		if (!paintedLiveWallpaper) {
			Window::SectionWidget::PaintBackground(
				p,
				chatTheme,
				QSize(std::max(cropW, canvasW), std::max(cropH, style::ConvertScale(600))),
				QRect(0, 0, cropW, cropH),
				true);
		}
	}

	auto context = controller->preparePaintContext({
		.theme = chatTheme,
		.clip = QRect(0, 0, canvasW, totalH),
		.visibleAreaPositionGlobal = QPoint(0, 0),
		.visibleAreaTop = 0,
		.visibleAreaWidth = canvasW,
		.visibleAreaHeight = std::max(cropH, totalH),
	});
	context.paused = true;
	context.selection = {};
	context.fullMessageSelected = false;
	context.messageSelection = nullptr;
	context.highlight = {};

	for (size_t i = 0; i < rows.size(); ++i) {
		const auto item = rows[i].item;
		const auto view = rows[i].view;
		const int drawY = rowOffsets[i] - cropTop;

		p.save();
		p.translate(-cropLeft, drawY);
		context.clip = QRect(cropLeft, -drawY, cropW, cropH);
		context.outbg = view->hasOutLayout();
		view->draw(p, context);
		p.restore();

		const bool drawAvatar = view->hasFromPhoto()
			&& (view->displayFromPhoto()
				|| (i + 1 == rows.size())
				|| (rows[i + 1].item->displayFrom() != item->displayFrom()));
		if (drawAvatar) {
			if (const auto from = item->displayFrom()) {
				auto upView = from->createUserpicView();
				const int upTop = drawY + view->height() - st::msgPhotoSize - view->marginBottom();
				from->paintUserpicLeft(
					p,
					upView,
					st::historyPhotoLeft - cropLeft,
					upTop,
					canvasW,
					st::msgPhotoSize);
			}
		}
	}

	return image;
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

	// Capture literal client-side renders BEFORE the modal layer opens over the chat.
	const QImage capturedBgRounded = CaptureClientMessageShot(controller, items, true, true);
	const QImage capturedBgSquare = CaptureClientMessageShot(controller, items, true, false);
	const QImage capturedTransparent = CaptureClientMessageShot(controller, items, false, false);
	const bool hasLiveCapture = !capturedBgRounded.isNull();

	struct ShotState {
		std::vector<ShotItemSnapshot> snapshots;
		QImage liveBgRounded;
		QImage liveBgSquare;
		QImage liveTransparent;
		bool hasLiveCapture = false;
		bool includeBackground = true;
		bool roundedCorners = true;
		QImage rendered;
	};

	auto box = Box([controller, items = std::move(items), capturedBgRounded, capturedBgSquare, capturedTransparent, hasLiveCapture](
			not_null<::Ui::GenericBox*> box) {
		const auto state = box->lifetime().make_state<ShotState>();
		state->liveBgRounded = capturedBgRounded;
		state->liveBgSquare = capturedBgSquare;
		state->liveTransparent = capturedTransparent;
		state->hasLiveCapture = hasLiveCapture;

		bool hasPendingPhoto = false;
		if (!hasLiveCapture) {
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
							hasPendingPhoto = true;
						}
					}
				}
				state->snapshots.push_back(ShotItemSnapshot{
					.from = from,
					.userpicView = from->createUserpicView(),
					.senderName = from->name(),
					.text = item->originalText().text,
					.richText = item->originalText(),
					.date = item->date(),
					.photo = photo,
					.fullId = item->fullId(),
				});
			}
		}

		box->setTitle(Spark::TrValue(
			"Message Shot",
			"Снимок сообщения",
			"Nachrichten-Screenshot"));
		box->setWidth(st::boxWideWidth);

		const auto layout = box->verticalLayout();
		::Ui::AddSkip(layout);

		const auto previewWidget = box->addRow(
			object_ptr<::Ui::RpWidget>(box),
			st::boxRowPadding);

		const auto rebuildRender = [=] {
			if (state->hasLiveCapture) {
				if (!state->includeBackground) {
					state->rendered = state->liveTransparent;
				} else {
					state->rendered = state->roundedCorners
						? state->liveBgRounded
						: state->liveBgSquare;
				}
			} else {
				state->rendered = RenderMessageShotImage(
					state->snapshots,
					ShotStyle::TelegramTheme,
					true,
					true);
			}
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
			const auto cappedH = std::clamp(scaledH, 100, 380);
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
			PainterHighQualityEnabler hq(p);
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
			if (!state->includeBackground) {
				// Subtle dark checkerboard behind transparent PNG preview
				const int cell = style::ConvertScale(8);
				p.save();
				QPainterPath clip;
				clip.addRoundedRect(QRectF(target), 10.0, 10.0);
				p.setClipPath(clip);
				for (int y = target.top(); y < target.bottom(); y += cell) {
					for (int x = target.left(); x < target.right(); x += cell) {
						const bool alt = (((x - target.left()) / cell) + ((y - target.top()) / cell)) % 2 == 0;
						p.fillRect(QRect(x, y, cell, cell), alt ? QColor(36, 39, 48) : QColor(26, 28, 35));
					}
				}
				p.restore();
			}
			p.drawImage(target, state->rendered);
		});

		if (state->hasLiveCapture) {
			::Ui::AddSkip(layout);
			const auto bgToggle = box->addRow(
				object_ptr<::Ui::Checkbox>(
					box,
					Spark::Tr(
						"Include chat background",
						"Включать фон чата",
						"Chat-Hintergrund einschließen"),
					state->includeBackground,
					st::defaultCheckbox),
				st::boxRowPadding);
			const auto roundToggle = box->addRow(
				object_ptr<::Ui::Checkbox>(
					box,
					Spark::Tr(
						"Rounded corners",
						"Скруглённые углы",
						"Abgerundete Ecken"),
					state->roundedCorners,
					st::defaultCheckbox),
				st::boxRowPadding);

			bgToggle->checkedChanges(
			) | rpl::on_next([=](bool checked) {
				state->includeBackground = checked;
				roundToggle->setDisabled(!checked);
				rebuildRender();
			}, bgToggle->lifetime());

			roundToggle->checkedChanges(
			) | rpl::on_next([=](bool checked) {
				state->roundedCorners = checked;
				rebuildRender();
			}, roundToggle->lifetime());
		}

		rebuildRender();

		if (hasPendingPhoto) {
			controller->session().downloaderTaskFinished(
			) | rpl::on_next([=] {
				rebuildRender();
			}, box->lifetime());
		}

		box->addLeftButton(
			Spark::TrValue(
				"Copy Image",
				"Копировать",
				"Kopieren"),
			[=] {
				rebuildRender();
				if (state->rendered.isNull()) {
					return;
				}
				QGuiApplication::clipboard()->setImage(state->rendered);
				box->showToast(Spark::Tr(
					"Message shot copied to clipboard.",
					"Снимок сообщения скопирован в буфер обмена.",
					"Nachrichten-Screenshot in Zwischenablage kopiert."));
			});

		box->addButton(
			Spark::TrValue(
				"Save PNG...",
				"Сохранить PNG...",
				"PNG speichern..."),
			[=] {
				rebuildRender();
				::FileDialog::GetWritePath(
					QPointer<QWidget>(box.get()),
					Spark::Tr(
						"Save Message Shot",
						"Сохранить снимок сообщения",
						"Nachrichten-Screenshot speichern"),
					Spark::Tr(
						"PNG Image (*.png);;",
						"Изображение PNG (*.png);;",
						"PNG-Bild (*.png);;")
						+ ::FileDialog::AllFilesFilter(),
					filedialogDefaultName(u"spark_message_shot"_q, u".png"_q),
					crl::guard(box, [=](QString &&path) {
						if (path.isEmpty()) {
							return;
						}
						if (state->rendered.save(path, "PNG")) {
							box->showToast(Spark::Tr(
								"Saved message shot to %1.",
								"Снимок сообщения сохранён в %1.",
								"Nachrichten-Screenshot unter %1 gespeichert.")
								.arg(QFileInfo(path).fileName()));
						} else {
							box->showToast(Spark::Tr(
								"Failed to save PNG image.",
								"Не удалось сохранить изображение PNG.",
								"PNG-Bild konnte nicht gespeichert werden."));
						}
					}));
			});

		box->addButton(
			Spark::TrValue("Close", "Закрыть", "Schließen"),
			[=] {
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
		box->setTitle(Spark::TrValue(
			"Local Bookmarks",
			"Локальные закладки",
			"Lokale Lesezeichen"));
		box->setWidth(st::boxWideWidth);

		const auto searchField = box->addRow(
			object_ptr<::Ui::InputField>(
				box,
				Spark::Ui::RoundedInputFieldStyle(),
				::Ui::InputField::Mode::SingleLine,
				Spark::TrValue(
					"Search bookmarks...",
					"Поиск по закладкам...",
					"Lesezeichen durchsuchen...")),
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
				box->showToast(Spark::Tr(
					"Chat is not loaded in this session yet.",
					"Чат ещё не загружен в этой сессии.",
					"Chat ist in dieser Sitzung noch nicht geladen."));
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
							? Spark::Tr(
								"No local bookmarks saved for this account.",
								"Для этого аккаунта нет сохранённых локальных закладок.",
								"Für dieses Konto sind keine lokalen Lesezeichen gespeichert.")
							: Spark::Tr(
								"No bookmarks match your search.",
								"Нет закладок, подходящих под запрос.",
								"Keine Lesezeichen entsprechen deiner Suche."),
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
						title = Spark::Tr(
							"Chat %1",
							"Чат %1",
							"Chat %1").arg(entry.peerId);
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
							Spark::Tr(
								"Jump to Message",
								"Перейти к сообщению",
								"Zur Nachricht springen"),
							[=] { jumpToBookmark(entry); },
							&st::menuIconShowInChat);
						menu->addAction(
							Spark::Tr(
								"Copy Text",
								"Копировать текст",
								"Text kopieren"),
							[=] {
								QGuiApplication::clipboard()->setText(
									entry.textPreview);
								box->showToast(Spark::Tr(
									"Bookmark text copied.",
									"Текст закладки скопирован.",
									"Lesezeichentext kopiert."));
							},
							&st::menuIconCopy);
						menu->addAction(
							Spark::Tr(
								"Remove Bookmark",
								"Удалить закладку",
								"Lesezeichen entfernen"),
							[=] {
								PowerTools::removeBookmark(
									accountId,
									entry.peerId,
									entry.msgId);
								(*rebuildList)();
								box->showToast(Spark::Tr(
									"Bookmark removed.",
									"Закладка удалена.",
									"Lesezeichen entfernt."));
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
		box->addButton(
			Spark::TrValue("Close", "Закрыть", "Schließen"),
			[=] {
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
	const auto initialTag = NextGen::peerCrmTag(accountId, peerId);

	auto box = Box([=](not_null<::Ui::GenericBox*> box) {
		const auto selectedTag = box->lifetime().make_state<NextGen::PeerCrmTagInfo>(
			initialTag);

		box->setTitle(rpl::single(Spark::Tr(
			"Sticky Note · %1",
			"Заметка · %1",
			"Haftnotiz · %1").arg(peerName)));
		box->setWidth(st::boxWideWidth);

		const auto layout = box->verticalLayout();
		::Ui::AddSkip(layout);
		::Ui::AddSubsectionTitle(
			layout,
			Spark::TrValue(
				"CRM Tag",
				"CRM-тег",
				"CRM-Tag"));

		const auto tagBar = box->addRow(
			object_ptr<::Ui::RpWidget>(box),
			st::boxRowPadding);
		tagBar->resize(tagBar->width(), 34);
		tagBar->setMinimumHeight(34);

		struct TagPreset {
			QString label;
			QColor color;
			bool clear = false;
		};
		const std::vector<TagPreset> presets = {
			{ Spark::Tr("VIP", "VIP", "VIP"), QColor(0xFFE5A93B), false },
			{ Spark::Tr("Work", "Работа", "Arbeit"), QColor(0xFF3B82F6), false },
			{ Spark::Tr("Client", "Клиент", "Kunde"), QColor(0xFF10B981), false },
			{ Spark::Tr("Priority", "Приоритет", "Priorität"), QColor(0xFFEF4444), false },
			{ Spark::Tr("Clear", "Убрать", "Leeren"), QColor(), true },
		};

		std::vector<::Ui::AbstractButton*> tagButtons;
		for (const auto &preset : presets) {
			const auto btn = ::Ui::CreateChild<::Ui::AbstractButton>(tagBar);
			btn->setPointerCursor(true);
			const auto label = preset.label;
			const auto color = preset.color;
			const auto isClear = preset.clear;
			btn->paintRequest() | rpl::on_next([=] {
				QPainter p(btn);
				p.setRenderHint(QPainter::Antialiasing, true);
				const auto r = QRectF(btn->rect()).adjusted(1, 1, -1, -1);
				QPainterPath path;
				path.addRoundedRect(r, 8.0, 8.0);
				const auto active = isClear
					? selectedTag->label.isEmpty()
					: (selectedTag->label == label);
				if (isClear) {
					p.fillPath(
						path,
						btn->isOver() ? st::windowBgOver->c : st::windowBg->c);
					auto border = st::windowSubTextFg->c;
					border.setAlpha(active ? 160 : 75);
					p.setPen(QPen(border, active ? 1.5 : 1.0));
					p.drawPath(path);
					p.setPen(st::windowSubTextFg->c);
				} else {
					auto fill = color;
					fill.setAlpha(active ? 225 : (btn->isOver() ? 100 : 48));
					p.fillPath(path, fill);
					p.setPen(QPen(color, active ? 2.0 : 1.0));
					p.drawPath(path);
					p.setPen(active ? QColor(255, 255, 255) : st::windowFg->c);
				}
				auto f = p.font();
				f.setPointSizeF(9.0);
				f.setWeight(active ? QFont::DemiBold : QFont::Normal);
				p.setFont(f);
				p.drawText(r, Qt::AlignCenter, label);
			}, btn->lifetime());
			btn->setClickedCallback([=] {
				if (isClear) {
					selectedTag->label.clear();
					selectedTag->color = QColor();
				} else {
					selectedTag->label = label;
					selectedTag->color = color;
				}
				tagBar->update();
			});
			tagButtons.push_back(btn);
		}

		tagBar->widthValue() | rpl::on_next([=](int w) {
			if (w <= 0 || tagButtons.empty()) {
				return;
			}
			const auto gap = 6;
			const auto count = int(tagButtons.size());
			const auto btnW = std::max(48, (w - gap * (count - 1)) / count);
			int x = 0;
			for (auto *btn : tagButtons) {
				btn->setGeometry(x, 2, btnW, 30);
				x += btnW + gap;
			}
		}, tagBar->lifetime());

		::Ui::AddSkip(layout);
		::Ui::AddSubsectionTitle(
			layout,
			Spark::TrValue(
				"Private Sticky Note",
				"Личная заметка",
				"Private Haftnotiz"));

		const auto noteField = box->addRow(
			object_ptr<::Ui::InputField>(
				box,
				Spark::Ui::RoundedInputFieldStyle(),
				::Ui::InputField::Mode::MultiLine,
				Spark::TrValue(
					"Write a private local note for this chat...",
					"Напишите личную локальную заметку для этого чата...",
					"Private lokale Notiz für diesen Chat schreiben..."),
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
			Spark::TrValue(
				"Local-only privacy note & CRM tag: stored strictly in Spark's "
				"local storage on this device and never sent to Telegram.",
				"Только локальная приватная заметка и CRM-тег: хранятся "
				"исключительно на этом устройстве и никогда не отправляются "
				"в Telegram.",
				"Nur lokale Datenschutznotiz & CRM-Tag: Werden ausschließlich "
				"lokal auf diesem Gerät gespeichert und niemals an Telegram "
				"gesendet."));

		box->addLeftButton(
			Spark::TrValue("Clear", "Очистить", "Leeren"),
			[=] {
				noteField->clear();
				selectedTag->label.clear();
				selectedTag->color = QColor();
				PowerTools::setPeerNote(accountId, peerId, QString());
				NextGen::clearPeerCrmTag(accountId, peerId);
				SparkSettings::publish(u"NextGen.StickyBarChanged"_q);
				box->showToast(Spark::Tr(
					"Sticky note & CRM tag cleared.",
					"Заметка и CRM-тег очищены.",
					"Haftnotiz & CRM-Tag geleert."));
				box->closeBox();
			});

		box->addButton(
			Spark::TrValue("Save", "Сохранить", "Speichern"),
			[=] {
				const auto note = noteField->getLastText().trimmed();
				PowerTools::setPeerNote(accountId, peerId, note);
				if (selectedTag->label.trimmed().isEmpty()) {
					NextGen::clearPeerCrmTag(accountId, peerId);
				} else {
					NextGen::setPeerCrmTag(
						accountId,
						peerId,
						selectedTag->label,
						selectedTag->color);
				}
				SparkSettings::publish(u"NextGen.StickyBarChanged"_q);
				box->showToast((note.isEmpty() && selectedTag->label.isEmpty())
					? Spark::Tr(
						"Sticky note & CRM tag cleared.",
						"Заметка и CRM-тег очищены.",
						"Haftnotiz & CRM-Tag geleert.")
					: Spark::Tr(
						"Sticky note & CRM tag saved locally.",
						"Заметка и CRM-тег сохранены локально.",
						"Haftnotiz & CRM-Tag lokal gespeichert."));
				box->closeBox();
			});

		box->addButton(
			Spark::TrValue("Cancel", "Отмена", "Abbrechen"),
			[=] {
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
		previewText = Spark::Tr(
			"[Media message]",
			"[Медиасообщение]",
			"[Mediennachricht]");
	}

	auto box = Box([=](not_null<::Ui::GenericBox*> box) {
		box->setTitle(Spark::TrValue("Remind Me", "Напомнить", "Erinnern"));
		box->setWidth(st::boxWideWidth);

		const auto layout = box->verticalLayout();
		::Ui::AddSkip(layout);
		::Ui::AddSubsectionTitle(
			layout,
			Spark::TrValue(
				"Quick Presets",
				"Быстрый выбор",
				"Schnellauswahl"));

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
			box->showToast(Spark::Tr(
				"Reminder set: %1.",
				"Напоминание установлено: %1.",
				"Erinnerung festgelegt: %1.").arg(label));
			if (*refreshPending) {
				(*refreshPending)();
			}
		};

		::Settings::AddButtonWithIcon(
			layout,
			Spark::TrValue(
				"In 15 minutes",
				"Через 15 минут",
				"In 15 Minuten"),
			st::settingsButton,
			{ &st::menuIconReschedule }
		)->setClickedCallback([=] {
			scheduleAt(
				QDateTime::currentSecsSinceEpoch() + 15 * 60,
				Spark::Tr(
					"in 15 minutes",
					"через 15 минут",
					"in 15 Minuten"));
		});

		::Settings::AddButtonWithIcon(
			layout,
			Spark::TrValue(
				"In 1 hour",
				"Через 1 час",
				"In 1 Stunde"),
			st::settingsButton,
			{ &st::menuIconReschedule }
		)->setClickedCallback([=] {
			scheduleAt(
				QDateTime::currentSecsSinceEpoch() + 60 * 60,
				Spark::Tr(
					"in 1 hour",
					"через 1 час",
					"in 1 Stunde"));
		});

		::Settings::AddButtonWithIcon(
			layout,
			Spark::TrValue(
				"In 3 hours",
				"Через 3 часа",
				"In 3 Stunden"),
			st::settingsButton,
			{ &st::menuIconReschedule }
		)->setClickedCallback([=] {
			scheduleAt(
				QDateTime::currentSecsSinceEpoch() + 3 * 3600,
				Spark::Tr(
					"in 3 hours",
					"через 3 часа",
					"in 3 Stunden"));
		});

		::Settings::AddButtonWithIcon(
			layout,
			Spark::TrValue(
				"Tomorrow at 09:00",
				"Завтра в 09:00",
				"Morgen um 09:00"),
			st::settingsButton,
			{ &st::menuIconReschedule }
		)->setClickedCallback([=] {
			const auto tomorrow = QDateTime(
				QDate::currentDate().addDays(1),
				QTime(9, 0));
			scheduleAt(
				tomorrow.toSecsSinceEpoch(),
				Spark::Tr(
					"tomorrow at 09:00",
					"завтра в 09:00",
					"morgen um 09:00"));
		});

		::Ui::AddSkip(layout);
		::Ui::AddSubsectionTitle(
			layout,
			Spark::TrValue(
				"Custom Delay",
				"Свой интервал",
				"Benutzerdefinierte Verzögerung"));

		const auto minutesField = box->addRow(
			object_ptr<::Ui::InputField>(
				box,
				Spark::Ui::RoundedInputFieldStyle(),
				::Ui::InputField::Mode::SingleLine,
				Spark::TrValue(
					"Minutes from now (e.g. 45)...",
					"Через сколько минут (напр. 45)...",
					"Minuten ab jetzt (z. B. 45)...")),
			st::boxRowPadding);

		::Settings::AddButtonWithIcon(
			layout,
			Spark::TrValue(
				"Set Custom Reminder",
				"Установить своё напоминание",
				"Eigene Erinnerung festlegen"),
			st::settingsButtonLight,
			{ &st::menuIconAdd }
		)->setClickedCallback([=] {
			bool ok = false;
			const auto mins = minutesField->getLastText().trimmed().toLongLong(&ok);
			if (!ok || mins <= 0 || mins > 525600) {
				minutesField->showError();
				box->showToast(Spark::Tr(
					"Enter a valid positive number of minutes.",
					"Введите положительное число минут.",
					"Gib eine gültige positive Minutenzahl ein."));
				return;
			}
			minutesField->clear();
			scheduleAt(
				QDateTime::currentSecsSinceEpoch() + mins * 60,
				Spark::Tr(
					"in %1 min",
					"через %1 мин",
					"in %1 Min.").arg(mins));
		});

		::Ui::AddSkip(layout);
		::Ui::AddSubsectionTitle(
			layout,
			Spark::TrValue(
				"Pending Reminders (Click to Cancel)",
				"Ожидающие напоминания (нажмите для отмены)",
				"Ausstehende Erinnerungen (zum Abbrechen klicken)"));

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
						Spark::Tr(
							"No pending reminders.",
							"Нет ожидающих напоминаний.",
							"Keine ausstehenden Erinnerungen."),
						st::boxLabel),
					st::boxRowPadding);
			} else {
				for (const auto &r : entries) {
					const auto label = r.peerName.isEmpty()
						? Spark::Tr("Chat %1", "Чат %1", "Chat %1").arg(r.peerId)
						: r.peerName;
					const auto row = ::Settings::AddButtonWithLabel(
						list,
						rpl::single(label),
						rpl::single(FormatLocalTimestamp(r.remindAt)),
						st::settingsButtonNoIcon);
					row->setClickedCallback([=] {
						PowerTools::removeReminder(r.id);
						box->showToast(Spark::Tr(
							"Reminder cancelled.",
							"Напоминание отменено.",
							"Erinnerung abgebrochen."));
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
		box->addButton(
			Spark::TrValue("Close", "Закрыть", "Schließen"),
			[=] {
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
		box->setTitle(Spark::TrValue(
			"Spam Filters & Shadowban",
			"Спам-фильтры и теневой бан",
			"Spamfilter & Shadowban"));
		box->setWidth(st::boxWideWidth);

		const auto layout = box->verticalLayout();
		::Ui::AddSkip(layout);
		::Ui::AddSubsectionTitle(
			layout,
			Spark::TrValue(
				"Local Protection",
				"Локальная защита",
				"Lokaler Schutz"));

		const auto spamToggle = ::Settings::AddButtonWithIcon(
			layout,
			Spark::TrValue(
				"Enable Keyword & Regex Spam Filter",
				"Включить спам-фильтр по словам и Regex",
				"Schlüsselwort- & Regex-Spamfilter aktivieren"),
			st::settingsButtonNoIcon);
		spamToggle->toggleOn(rpl::single(PowerTools::spamFilterEnabled()));
		spamToggle->toggledChanges(
		) | rpl::on_next([](bool enabled) {
			PowerTools::setSpamFilterEnabled(enabled);
		}, spamToggle->lifetime());

		const auto shadowToggle = ::Settings::AddButtonWithIcon(
			layout,
			Spark::TrValue(
				"Enable Local Peer Shadowban",
				"Включить локальный теневой бан собеседников",
				"Lokalen Peer-Shadowban aktivieren"),
			st::settingsButtonNoIcon);
		shadowToggle->toggleOn(rpl::single(PowerTools::shadowbanEnabled()));
		shadowToggle->toggledChanges(
		) | rpl::on_next([](bool enabled) {
			PowerTools::setShadowbanEnabled(enabled);
		}, shadowToggle->lifetime());

		::Ui::AddSkip(layout);
		::Ui::AddSubsectionTitle(
			layout,
			Spark::TrValue(
				"Add Spam Rule",
				"Добавить правило спама",
				"Spamregel hinzufügen"));

		const auto patternField = box->addRow(
			object_ptr<::Ui::InputField>(
				box,
				Spark::Ui::RoundedInputFieldStyle(),
				::Ui::InputField::Mode::SingleLine,
				Spark::TrValue(
					"Keyword or QRegularExpression pattern...",
					"Ключевое слово или шаблон QRegularExpression...",
					"Schlüsselwort oder QRegularExpression-Muster...")),
			st::boxRowPadding);

		const auto regexCheckbox = box->addRow(
			object_ptr<::Ui::Checkbox>(
				box,
				Spark::Tr(
					"Regular Expression (Regex)",
					"Регулярное выражение (Regex)",
					"Regulärer Ausdruck (Regex)"),
				false,
				st::defaultCheckbox),
			st::boxRowPadding);

		const auto rulesLayout = std::make_shared<::Ui::VerticalLayout*>(nullptr);
		const auto shadowLayout = std::make_shared<::Ui::VerticalLayout*>(nullptr);
		const auto rebuildAll = std::make_shared<Fn<void()>>();

		::Settings::AddButtonWithIcon(
			layout,
			Spark::TrValue(
				"Add Filter Rule",
				"Добавить правило фильтра",
				"Filterregel hinzufügen"),
			st::settingsButtonLight,
			{ &st::menuIconAdd }
		)->setClickedCallback([=] {
			const auto pattern = patternField->getLastText().trimmed();
			if (pattern.isEmpty()) {
				patternField->showError();
				box->showToast(Spark::Tr(
					"Enter a keyword or regex pattern.",
					"Введите ключевое слово или шаблон Regex.",
					"Gib ein Schlüsselwort oder Regex-Muster ein."));
				return;
			}
			QString err;
			if (!PowerTools::addSpamFilter(
					pattern,
					regexCheckbox->checked(),
					&err)) {
				patternField->showError();
				box->showToast(err.isEmpty()
					? Spark::Tr(
						"Invalid spam filter rule.",
						"Некорректное правило спам-фильтра.",
						"Ungültige Spamfilter-Regel.")
					: err);
				return;
			}
			patternField->clear();
			box->showToast(Spark::Tr(
				"Spam filter rule added.",
				"Правило спам-фильтра добавлено.",
				"Spamfilter-Regel hinzugefügt."));
			if (*rebuildAll) {
				(*rebuildAll)();
			}
		});

		::Ui::AddSkip(layout);
		::Ui::AddSubsectionTitle(
			layout,
			Spark::TrValue(
				"Active Spam Rules",
				"Активные правила спама",
				"Aktive Spamregeln"));
		*rulesLayout = box->addRow(
			object_ptr<::Ui::VerticalLayout>(box),
			QMargins());

		::Ui::AddSkip(layout);
		::Ui::AddSubsectionTitle(
			layout,
			Spark::TrValue(
				"Shadowbanned Peers (Click to Unban)",
				"Скрытые собеседники (нажмите для снятия)",
				"Shadowban-Peers (zum Aufheben klicken)"));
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
							Spark::Tr(
								"No spam filter rules configured.",
								"Правила спам-фильтра не настроены.",
								"Keine Spamfilter-Regeln konfiguriert."),
							st::boxLabel),
						st::boxRowPadding);
				} else {
					for (const auto &rule : rules) {
						const auto title = u"%1 %2"_q.arg(
							rule.isRegex
								? Spark::Tr("[Regex]", "[Regex]", "[Regex]")
								: Spark::Tr(
									"[Keyword]",
									"[Слово]",
									"[Schlüsselwort]"),
							rule.pattern);
						const auto row = ::Settings::AddButtonWithLabel(
							rl,
							rpl::single(title),
							rpl::single(rule.enabled
								? Spark::Tr("Active", "Активно", "Aktiv")
								: Spark::Tr("Paused", "Пауза", "Pausiert")),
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
							box->showToast(Spark::Tr(
								"Removed spam rule.",
								"Правило спам-фильтра удалено.",
								"Spamregel entfernt."));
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
								rule.enabled
									? Spark::Tr(
										"Pause Rule",
										"Приостановить правило",
										"Regel pausieren")
									: Spark::Tr(
										"Enable Rule",
										"Включить правило",
										"Regel aktivieren"),
								[=] {
									PowerTools::setSpamFilterRuleEnabled(
										rule.id,
										!rule.enabled);
									(*rebuildAll)();
								},
								&st::menuIconEdit);
							menu->addAction(
								Spark::Tr(
									"Delete Rule",
									"Удалить правило",
									"Regel löschen"),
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
							Spark::Tr(
								"No shadowbanned peers for this account.",
								"Для этого аккаунта нет скрытых собеседников.",
								"Keine Shadowban-Peers für dieses Konto."),
							st::boxLabel),
						st::boxRowPadding);
				} else {
					for (const auto &entry : banned) {
						const auto name = entry.label.isEmpty()
							? Spark::Tr(
								"Peer %1",
								"Собеседник %1",
								"Peer %1").arg(entry.peerId)
							: entry.label;
						const auto row = ::Settings::AddButtonWithLabel(
							sl,
							rpl::single(name),
							rpl::single(Spark::Tr(
								"Unban",
								"Снять",
								"Aufheben")),
							st::settingsButtonNoIcon);
						row->setClickedCallback([=] {
							PowerTools::setPeerShadowbanned(
								accountId,
								entry.peerId,
								false);
							box->showToast(Spark::Tr(
								"Removed local shadowban for %1.",
								"Локальный теневой бан для %1 снят.",
								"Lokalen Shadowban für %1 aufgehoben.")
								.arg(name));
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
		box->addButton(
			Spark::TrValue("Close", "Закрыть", "Schließen"),
			[=] {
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
		box->setTitle(Spark::TrValue(
			"Math & Expression Evaluator",
			"Калькулятор выражений",
			"Mathe- & Ausdrucksrechner"));
		box->setWidth(st::boxWideWidth);

		const auto exprField = box->addRow(
			object_ptr<::Ui::InputField>(
				box,
				Spark::Ui::RoundedInputFieldStyle(),
				::Ui::InputField::Mode::SingleLine,
				Spark::TrValue(
					"Expression (e.g. (12 + 8) * 3, sqrt(144), 2^10)...",
					"Выражение (напр. (12 + 8) * 3, sqrt(144), 2^10)...",
					"Ausdruck (z. B. (12 + 8) * 3, sqrt(144), 2^10)..."),
				initialExpr),
			st::boxRowPadding);
		box->setFocusCallback([=] {
			exprField->setFocusFast();
		});

		const auto promptText = Spark::Tr(
			"Type a math expression above.",
			"Введите математическое выражение выше.",
			"Gib oben einen mathematischen Ausdruck ein.");

		::Ui::AddSkip(box->verticalLayout());
		const auto resultLabel = box->addRow(
			object_ptr<::Ui::FlatLabel>(
				box,
				promptText,
				st::boxLabel),
			st::boxRowPadding);
		resultLabel->setSelectable(true);

		const auto evaluateNow = [=] {
			const auto raw = exprField->getLastText().trimmed();
			if (raw.isEmpty()) {
				state->lastResult = {};
				resultLabel->setText(promptText);
				return;
			}
			state->lastResult = PowerTools::evaluateMathExpression(raw);
			if (state->lastResult.ok) {
				resultLabel->setText(u"= %1"_q.arg(state->lastResult.formatted));
			} else {
				resultLabel->setText(state->lastResult.error.isEmpty()
					? Spark::Tr(
						"Invalid expression.",
						"Некорректное выражение.",
						"Ungültiger Ausdruck.")
					: state->lastResult.error);
			}
		};

		exprField->changes() | rpl::on_next([=] {
			evaluateNow();
		}, box->lifetime());

		evaluateNow();

		box->addLeftButton(
			Spark::TrValue(
				"Copy Result",
				"Копировать результат",
				"Ergebnis kopieren"),
			[=] {
				if (!state->lastResult.ok || state->lastResult.formatted.isEmpty()) {
					box->showToast(Spark::Tr(
						"No valid result to copy.",
						"Нет корректного результата для копирования.",
						"Kein gültiges Ergebnis zum Kopieren."));
					return;
				}
				QGuiApplication::clipboard()->setText(state->lastResult.formatted);
				box->showToast(Spark::Tr(
					"Result copied to clipboard.",
					"Результат скопирован в буфер обмена.",
					"Ergebnis in Zwischenablage kopiert."));
			});

		if (insertCallback) {
			box->addButton(
				Spark::TrValue(
					"Insert Result",
					"Вставить результат",
					"Ergebnis einfügen"),
				[=] {
					if (!state->lastResult.ok || state->lastResult.formatted.isEmpty()) {
						box->showToast(Spark::Tr(
							"Enter a valid expression first.",
							"Сначала введите корректное выражение.",
							"Gib zuerst einen gültigen Ausdruck ein."));
						return;
					}
					insertCallback(state->lastResult.formatted);
					box->closeBox();
				});
		}

		box->addButton(
			Spark::TrValue("Close", "Закрыть", "Schließen"),
			[=] {
				box->closeBox();
			});
	});

	controller->show(std::move(box), ::Ui::LayerOption::KeepOther);
}

void ShowDeviceModelBox(
		not_null<Window::SessionController*> controller) {
	const auto initialModel = Core::App().settings().customDeviceModel();

	auto box = Box([=](not_null<::Ui::GenericBox*> box) {
		box->setTitle(Spark::TrValue(
			"Custom Device Model",
			"Своя модель устройства",
			"Benutzerdefiniertes Gerätemodell"));
		box->setWidth(st::boxWideWidth);

		const auto modelField = box->addRow(
			object_ptr<::Ui::InputField>(
				box,
				Spark::Ui::RoundedInputFieldStyle(),
				::Ui::InputField::Mode::SingleLine,
				Spark::TrValue(
					"Device model (empty = system default)...",
					"Модель устройства (пусто = по умолчанию)...",
					"Gerätemodell (leer = Systemstandard)..."),
				initialModel),
			st::boxRowPadding);
		box->setFocusCallback([=] {
			modelField->setFocusFast();
		});

		const auto layout = box->verticalLayout();
		::Ui::AddSkip(layout);
		::Ui::AddSubsectionTitle(
			layout,
			Spark::TrValue("Presets", "Шаблоны", "Vorlagen"));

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
			Spark::TrValue(
				"Reset to System Default",
				"Сбросить на системную по умолчанию",
				"Auf Systemstandard zurücksetzen"),
			st::settingsButton,
			{ &st::menuIconRestore }
		)->setClickedCallback([=] {
			modelField->setText(QString());
		});

		::Ui::AddSkip(layout);
		::Ui::AddDividerText(
			layout,
			Spark::TrValue(
				"Saved immediately to client settings. Active sessions keep "
				"their reported device model until reconnect or a new login.",
				"Сохраняется сразу в настройках клиента. Активные сессии "
				"сохраняют текущую модель устройства до переподключения или "
				"нового входа.",
				"Wird sofort in den Client-Einstellungen gespeichert. Aktive "
				"Sitzungen behalten ihr gemeldetes Gerätemodell bis zur "
				"Neuverbindung oder einer neuen Anmeldung."));

		box->addButton(
			Spark::TrValue("Save", "Сохранить", "Speichern"),
			[=] {
				Core::App().settings().setCustomDeviceModel(
					modelField->getLastText().trimmed());
				Core::App().saveSettingsDelayed();
				box->showToast(Spark::Tr(
					"Device model saved (applies on reconnect or new login).",
					"Модель устройства сохранена (применится при "
					"переподключении или новом входе).",
					"Gerätemodell gespeichert (gilt bei Neuverbindung oder "
					"neuer Anmeldung)."));
				box->closeBox();
			});

		box->addButton(
			Spark::TrValue("Cancel", "Отмена", "Abbrechen"),
			[=] {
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
		box->setTitle(Spark::TrValue(
			"Spark Backup & Restore",
			"Резервное копирование Spark",
			"Spark Sicherung & Wiederherstellung"));
		box->setWidth(st::boxWideWidth);

		const auto layout = box->verticalLayout();
		::Ui::AddSkip(layout);
		::Ui::AddSubsectionTitle(
			layout,
			Spark::TrValue(
				"Local Data Backup",
				"Локальное резервное копирование",
				"Lokale Datensicherung"));

		const auto statusLabel = box->addRow(
			object_ptr<::Ui::FlatLabel>(
				box,
				Spark::Tr(
					"Export or restore Spark settings, local bookmarks, sticky "
					"notes, spam rules, shadowbans, and pending reminders.",
					"Экспорт или восстановление настроек Spark, локальных "
					"закладок, заметок, правил спама, теневых банов и "
					"ожидающих напоминаний.",
					"Exportiere oder stelle Spark-Einstellungen, lokale "
					"Lesezeichen, Haftnotizen, Spamregeln, Shadowbans und "
					"ausstehende Erinnerungen wieder her."),
				st::boxLabel),
			st::boxRowPadding);

		::Ui::AddSkip(layout);

		::Settings::AddButtonWithIcon(
			layout,
			Spark::TrValue(
				"Export Backup (.sparkbackup.json)...",
				"Экспортировать копию (.sparkbackup.json)...",
				"Sicherung exportieren (.sparkbackup.json)..."),
			st::settingsButtonLight,
			{ &st::menuIconSaveImage }
		)->setClickedCallback([=] {
			::FileDialog::GetWritePath(
				QPointer<QWidget>(box.get()),
				Spark::Tr(
					"Export Spark Backup",
					"Экспорт резервной копии Spark",
					"Spark-Sicherung exportieren"),
				Spark::Tr(
					"Spark Backup (*.sparkbackup.json);;JSON (*.json);;",
					"Резервная копия Spark (*.sparkbackup.json);;JSON (*.json);;",
					"Spark-Sicherung (*.sparkbackup.json);;JSON (*.json);;")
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
						statusLabel->setText(Spark::Tr(
							"Exported backup to %1.",
							"Резервная копия экспортирована в %1.",
							"Sicherung nach %1 exportiert.").arg(name));
						box->showToast(Spark::Tr(
							"Backup exported to %1.",
							"Резервная копия экспортирована в %1.",
							"Sicherung nach %1 exportiert.").arg(name));
					} else {
						statusLabel->setText(Spark::Tr(
							"Export failed: %1",
							"Ошибка экспорта: %1",
							"Export fehlgeschlagen: %1").arg(err));
						box->showToast(Spark::Tr(
							"Failed to write backup file.",
							"Не удалось записать файл резервной копии.",
							"Sicherungsdatei konnte nicht geschrieben werden."));
					}
				}));
		});

		::Settings::AddButtonWithIcon(
			layout,
			Spark::TrValue(
				"Import Backup (.sparkbackup.json)...",
				"Импортировать копию (.sparkbackup.json)...",
				"Sicherung importieren (.sparkbackup.json)..."),
			st::settingsButton,
			{ &st::menuIconRestore }
		)->setClickedCallback([=] {
			::FileDialog::GetOpenPath(
				QPointer<QWidget>(box.get()),
				Spark::Tr(
					"Import Spark Backup",
					"Импорт резервной копии Spark",
					"Spark-Sicherung importieren"),
				Spark::Tr(
					"Spark Backup (*.sparkbackup.json);;JSON (*.json);;",
					"Резервная копия Spark (*.sparkbackup.json);;JSON (*.json);;",
					"Spark-Sicherung (*.sparkbackup.json);;JSON (*.json);;")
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
						box->showToast(Spark::Tr(
							"Selected backup file is empty.",
							"Выбранный файл резервной копии пуст.",
							"Ausgewählte Sicherungsdatei ist leer."));
						return;
					}
					QString summary;
					if (PowerTools::importBackupJson(bytes, accountId, &summary)) {
						const auto msg = summary.isEmpty()
							? Spark::Tr(
								"Backup imported successfully.",
								"Резервная копия успешно импортирована.",
								"Sicherung erfolgreich importiert.")
							: summary;
						statusLabel->setText(msg);
						box->showToast(msg);
					} else {
						const auto err = summary.isEmpty()
							? Spark::Tr(
								"Invalid or corrupted backup file.",
								"Неверный или повреждённый файл резервной копии.",
								"Ungültige oder beschädigte Sicherungsdatei.")
							: summary;
						statusLabel->setText(err);
						box->showToast(err);
					}
				}));
		});

		::Ui::AddSkip(layout);
		::Ui::AddDividerText(
			layout,
			Spark::TrValue(
				"Backups contain only Spark local preferences and metadata "
				"— never Telegram auth keys, passcodes, or API credentials.",
				"Резервные копии содержат только локальные настройки и "
				"метаданные Spark — никогда ключи авторизации Telegram, "
				"код-пароли или API-данные.",
				"Sicherungen enthalten nur lokale Spark-Einstellungen und "
				"Metadaten — niemals Telegram-Auth-Schlüssel, Passcodes oder "
				"API-Zugangsdaten."));

		box->addButton(
			Spark::TrValue("Close", "Закрыть", "Schließen"),
			[=] {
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
				senderName = Spark::Tr(
					"User %1",
					"Пользователь %1",
					"Nutzer %1").arg(rec.snapshot.senderId);
			}
		} else {
			senderName = peerName;
		}
		auto text = rec.snapshot.textPlain;
		if (text.isEmpty() && !rec.snapshot.mediaPath.isEmpty()) {
			text = Spark::Tr(
				"[Deleted Media: %1]",
				"[Удалённый файл: %1]",
				"[Gelöschte Medien: %1]").arg(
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
	const auto sharedSeenIds = std::make_shared<std::set<MsgId>>(
		std::move(seenIds));
	const auto weakSession = base::make_weak(&session);
	const auto tdPeerId = peer->id;

	auto box = Box([=](not_null<::Ui::GenericBox*> box) {
		struct ArchiveState {
			ExportFormat format = ExportFormat::Html;
			int serverDepth = 0;
			bool exporting = false;
			int fetchedCount = 0;
			mtpRequestId activeRequestId = 0;
			::Ui::FlatLabel *progressLabel = nullptr;
		};
		const auto st = box->lifetime().make_state<ArchiveState>();

		box->lifetime().add([weakSession, st] {
			if (st->activeRequestId) {
				if (const auto s = weakSession.get()) {
					s->api().request(st->activeRequestId).cancel();
				}
				st->activeRequestId = 0;
			}
		});

		box->setTitle(rpl::single(Spark::Tr(
			"Export Chat Archive · %1",
			"Экспорт архива чата · %1",
			"Chat-Archiv exportieren · %1").arg(peerName)));
		box->setWidth(st::boxWideWidth);

		const auto layout = box->verticalLayout();
		::Ui::AddSkip(layout);
		::Ui::AddSubsectionTitle(
			layout,
			Spark::TrValue(
				"Archive Scope",
				"Состав архива",
				"Archivumfang"));

		st->progressLabel = box->addRow(
			object_ptr<::Ui::FlatLabel>(
				box,
				Spark::Tr(
					"Ready to export %1 loaded message(s) plus %2 archived "
					"deleted message(s) (%3 total).",
					"Готово к экспорту: %1 загруженных и %2 архивированных "
					"удалённых сообщений (всего %3).",
					"Bereit zum Exportieren von %1 geladenen und %2 "
					"archivierten gelöschten Nachrichten (insgesamt %3).").arg(
					QString::number(loadedCount),
					QString::number(deletedAddedCount),
					QString::number(sharedMessages->size())),
				st::boxLabel),
			st::boxRowPadding);

		::Ui::AddSkip(layout);
		::Ui::AddSubsectionTitle(
			layout,
			Spark::TrValue(
				"Server History Depth",
				"Глубина истории с сервера",
				"Server-Verlaufstiefe"));

		const auto depthGroup = std::make_shared<::Ui::RadioenumGroup<int>>(0);
		const auto addDepthRadio = [&](int depth, const QString &label) {
			box->addRow(
				object_ptr<::Ui::Radioenum<int>>(
					box,
					depthGroup,
					depth,
					label,
					st::defaultCheckbox),
				st::boxRowPadding);
		};
		addDepthRadio(
			0,
			Spark::Tr(
				"Loaded Messages Only",
				"Только загруженные сообщения",
				"Nur geladene Nachrichten"));
		addDepthRadio(
			500,
			Spark::Tr(
				"Fetch up to 500 Messages from Server",
				"Догрузить до 500 сообщений с сервера",
				"Bis zu 500 Nachrichten vom Server abrufen"));
		addDepthRadio(
			2000,
			Spark::Tr(
				"Fetch up to 2,000 Messages from Server",
				"Догрузить до 2 000 сообщений с сервера",
				"Bis zu 2.000 Nachrichten vom Server abrufen"));
		depthGroup->setChangedCallback([=](int next) {
			if (!st->exporting) {
				st->serverDepth = next;
			}
		});

		::Ui::AddSkip(layout);
		::Ui::AddSubsectionTitle(
			layout,
			Spark::TrValue(
				"Output Format",
				"Формат вывода",
				"Ausgabeformat"));

		const auto group = std::make_shared<::Ui::RadioenumGroup<ExportFormat>>(
			st->format);
		box->addRow(
			object_ptr<::Ui::Radioenum<ExportFormat>>(
				box,
				group,
				ExportFormat::Html,
				Spark::Tr(
					"Searchable Dark-Mode HTML (.html)",
					"Тёмный HTML с поиском (.html)",
					"Durchsuchbares Dark-Mode-HTML (.html)"),
				st::defaultCheckbox),
			st::boxRowPadding);
		box->addRow(
			object_ptr<::Ui::Radioenum<ExportFormat>>(
				box,
				group,
				ExportFormat::Json,
				Spark::Tr(
					"Structured JSON (.json)",
					"Структурированный JSON (.json)",
					"Strukturiertes JSON (.json)"),
				st::defaultCheckbox),
			st::boxRowPadding);
		group->setChangedCallback([=](ExportFormat next) {
			if (!st->exporting) {
				st->format = next;
			}
		});

		const auto weakBox = QPointer<::Ui::GenericBox>(box.get());

		const auto writeArchiveFile = [=](const QString &path, bool isHtml) {
			if (!weakBox) {
				return;
			}
			std::sort(
				sharedMessages->begin(),
				sharedMessages->end(),
				[](const ExportMessage &a, const ExportMessage &b) {
					if (a.date != b.date) {
						return a.date < b.date;
					}
					return a.msgId < b.msgId;
				});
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
				weakBox->showToast(Spark::Tr(
					"Exported %1 messages to %2.",
					"Экспортировано %1 сообщений в %2.",
					"%1 Nachrichten nach %2 exportiert.").arg(
					QString::number(sharedMessages->size()),
					QFileInfo(path).fileName()));
				weakBox->closeBox();
			} else {
				st->exporting = false;
				weakBox->showToast(Spark::Tr(
					"Export failed: %1",
					"Ошибка экспорта: %1",
					"Export fehlgeschlagen: %1").arg(err));
			}
		};

		const auto fetchChunk = std::make_shared<Fn<void(
			int32,
			int,
			QString,
			bool)>>();
		*fetchChunk = [=](
				int32 offsetId,
				int targetDepth,
				const QString &outPath,
				bool isHtml) {
			if (!weakBox) {
				return;
			}
			const auto s = weakSession.get();
			const auto targetPeer = s ? s->data().peerLoaded(tdPeerId) : nullptr;
			if (!s || !targetPeer) {
				writeArchiveFile(outPath, isHtml);
				return;
			}
			const auto chunkLimit = std::clamp(
				targetDepth - st->fetchedCount,
				1,
				100);
			st->activeRequestId = s->api().request(MTPmessages_GetHistory(
				targetPeer->input(),
				MTP_int(offsetId),
				MTP_int(0),
				MTP_int(0),
				MTP_int(chunkLimit),
				MTP_int(0),
				MTP_int(0),
				MTP_long(0)
			)).done([=](const MTPmessages_Messages &result) {
				st->activeRequestId = 0;
				if (!weakBox) {
					return;
				}
				const auto s2 = weakSession.get();
				if (!s2) {
					writeArchiveFile(outPath, isHtml);
					return;
				}
				int batchCount = 0;
				int32 minBatchId = offsetId;
				bool hasMinId = false;

				result.match([&](const MTPDmessages_messagesNotModified &) {
				}, [&](const auto &data) {
					s2->data().processUsers(data.vusers());
					s2->data().processChats(data.vchats());
					s2->data().processMessages(
						data.vmessages(),
						NewMessageType::Existing);

					const auto &vec = data.vmessages().v;
					batchCount = int(vec.size());
					for (const auto &msg : vec) {
						const auto tdMsgId = IdFromMessage(msg);
						const auto rawId = static_cast<int32>(tdMsgId.bare);
						if (rawId > 0 && (!hasMinId || rawId < minBatchId)) {
							minBatchId = rawId;
							hasMinId = true;
						}
						const auto sparkId = static_cast<MsgId>(tdMsgId.bare);
						if (sparkId <= 0
							|| !sharedSeenIds->insert(sparkId).second) {
							continue;
						}
						if (const auto item = s2->data().message(
								tdPeerId,
								tdMsgId)) {
							sharedMessages->push_back(ExportMessage{
								.msgId = sparkId,
								.date = item->date(),
								.senderName = item->from()->name(),
								.text = DescribeItemTextForArchive(item),
								.deleted = item->sparkDeleted(),
								.outgoing = item->out(),
							});
						}
					}
				});

				st->fetchedCount += batchCount;
				if (st->progressLabel) {
					st->progressLabel->setText(Spark::Tr(
						"Fetched %1 / %2 messages from server (%3 total in archive)...",
						"Загружено %1 / %2 сообщений с сервера (всего в архиве: %3)...",
						"%1 / %2 Nachrichten vom Server abgerufen (%3 gesamt)...")
						.arg(QString::number(st->fetchedCount))
						.arg(QString::number(targetDepth))
						.arg(QString::number(sharedMessages->size())));
				}

				const auto canContinue = (batchCount > 0)
					&& hasMinId
					&& (minBatchId > 1)
					&& (offsetId == 0 || minBatchId < offsetId)
					&& (st->fetchedCount < targetDepth);
				if (!canContinue) {
					writeArchiveFile(outPath, isHtml);
					return;
				}
				base::call_delayed(crl::time(250), weakBox.data(), [=] {
					if (weakBox && st->exporting) {
						(*fetchChunk)(minBatchId, targetDepth, outPath, isHtml);
					}
				});
			}).fail([=](const MTP::Error &error) {
				st->activeRequestId = 0;
				if (!weakBox) {
					return;
				}
				weakBox->showToast(Spark::Tr(
					"Server fetch paused (%1); exporting %2 collected messages.",
					"Загрузка с сервера прервана (%1); экспорт %2 сообщений.",
					"Serverabruf gestoppt (%1); %2 gesammelte Nachrichten werden exportiert.")
					.arg(error.type())
					.arg(sharedMessages->size()));
				writeArchiveFile(outPath, isHtml);
			}).send();
		};

		box->addButton(
			Spark::TrValue("Export...", "Экспорт...", "Exportieren..."),
			[=] {
				if (st->exporting) {
					return;
				}
				const auto isHtml = (st->format == ExportFormat::Html);
				const auto depth = st->serverDepth;
				const auto ext = isHtml ? u".html"_q : u".json"_q;
				const auto filter = isHtml
					? Spark::Tr(
						"HTML Archive (*.html);;",
						"HTML-архив (*.html);;",
						"HTML-Archiv (*.html);;")
						+ ::FileDialog::AllFilesFilter()
					: Spark::Tr(
						"JSON Archive (*.json);;",
						"JSON-архив (*.json);;",
						"JSON-Archiv (*.json);;")
						+ ::FileDialog::AllFilesFilter();
				::FileDialog::GetWritePath(
					weakBox,
					Spark::Tr(
						"Export Chat Archive",
						"Экспорт архива чата",
						"Chat-Archiv exportieren"),
					filter,
					filedialogDefaultName(u"spark_chat_archive"_q, ext),
					crl::guard(box, [=](QString &&path) {
						if (path.isEmpty() || !weakBox) {
							return;
						}
						st->exporting = true;
						if (depth <= 0) {
							writeArchiveFile(path, isHtml);
							return;
						}
						st->fetchedCount = 0;
						if (st->progressLabel) {
							st->progressLabel->setText(Spark::Tr(
								"Fetching server history: 0 / %1 messages...",
								"Загрузка истории с сервера: 0 / %1 сообщений...",
								"Serververlauf wird abgerufen: 0 / %1 Nachrichten...")
								.arg(QString::number(depth)));
						}
						(*fetchChunk)(0, depth, path, isHtml);
					}));
			});

		box->addButton(
			Spark::TrValue("Close", "Закрыть", "Schließen"),
			[=] {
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
				controller->showToast(Spark::Tr(
					"Downloading photo to local cache — try again in a moment.",
					"Загрузка фото в локальный кэш — повторите через секунду.",
					"Foto wird in den lokalen Cache geladen — versuche es gleich noch einmal."));
				return;
			}
			if (!resendToCurrentChat) {
				const auto largeImg = large->original();
				::FileDialog::GetWritePath(
					Core::App().getFileDialogParent(),
					Spark::Tr(
						"Save Protected Photo",
						"Сохранить защищённое фото",
						"Geschütztes Foto speichern"),
					Spark::Tr(
						"PNG Image (*.png);;JPEG Image (*.jpg);;",
						"Изображение PNG (*.png);;Изображение JPEG (*.jpg);;",
						"PNG-Bild (*.png);;JPEG-Bild (*.jpg);;")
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
								? Spark::Tr(
									"Saved photo to %1.",
									"Фото сохранено в %1.",
									"Foto unter %1 gespeichert.").arg(
									QFileInfo(path).fileName())
								: Spark::Tr(
									"Failed to save photo.",
									"Не удалось сохранить фото.",
									"Foto konnte nicht gespeichert werden."));
						}
					}));
				return;
			}
			auto list = ::Storage::PrepareMediaFromImage(
				large->original(),
				photoMedia->imageBytes(Data::PhotoSize::Large),
				st::sendMediaPreviewSize);
			if (list.files.empty()) {
				controller->showToast(Spark::Tr(
					"Could not prepare local photo copy.",
					"Не удалось подготовить локальную копию фото.",
					"Lokale Fotokopie konnte nicht vorbereitet werden."));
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
				? Spark::Tr(
					"Re-uploaded photo locally to chat.",
					"Фото повторно отправлено в чат локально.",
					"Foto lokal erneut in den Chat hochgeladen.")
				: Spark::Tr(
					"Saved local photo copy to Saved Messages.",
					"Локальная копия фото сохранена в Избранное.",
					"Lokale Fotokopie in Gespeicherten Nachrichten gesichert."));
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
					controller->showToast(Spark::Tr(
						"Downloading media to local cache — try again in a moment.",
						"Загрузка файла в локальный кэш — повторите через секунду.",
						"Medien werden in den lokalen Cache geladen — versuche es gleich noch einmal."));
					return;
				}
				const auto suggested = doc->filename().isEmpty()
					? u"spark_protected_file"_q
					: doc->filename();
				::FileDialog::GetWritePath(
					Core::App().getFileDialogParent(),
					Spark::Tr(
						"Save Protected Media",
						"Сохранить защищённый файл",
						"Geschützte Medien speichern"),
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
								? Spark::Tr(
									"Saved media to %1.",
									"Файл сохранён в %1.",
									"Medien unter %1 gespeichert.").arg(
									QFileInfo(path).fileName())
								: Spark::Tr(
									"Failed to save media.",
									"Не удалось сохранить файл.",
									"Medien konnten nicht gespeichert werden."));
						}
					}));
				return;
			}

			if (!hasFile && !hasBytes) {
				doc->save(item->fullId(), QString());
				controller->showToast(Spark::Tr(
					"Downloading media to local cache — try again in a moment.",
					"Загрузка файла в локальный кэш — повторите через секунду.",
					"Medien werden in den lokalen Cache geladen — versuche es gleich noch einmal."));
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
				controller->showToast(Spark::Tr(
					"Could not prepare local media copy.",
					"Не удалось подготовить локальную копию файла.",
					"Lokale Medienkopie konnte nicht vorbereitet werden."));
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
				? Spark::Tr(
					"Re-uploaded media locally to chat.",
					"Файл повторно отправлен в чат локально.",
					"Medien lokal erneut in den Chat hochgeladen.")
				: Spark::Tr(
					"Saved local media copy to Saved Messages.",
					"Локальная копия файла сохранена в Избранное.",
					"Lokale Medienkopie in Gespeicherten Nachrichten gesichert."));
			return;
		}
	}

	const auto text = item->originalText().text;
	if (text.isEmpty()) {
		controller->showToast(Spark::Tr(
			"This message has no text or supported cached media.",
			"В этом сообщении нет текста или поддерживаемых кэшированных медиа.",
			"Diese Nachricht enthält keinen Text und keine unterstützten zwischengespeicherten Medien."));
		return;
	}
	if (!resendToCurrentChat) {
		QGuiApplication::clipboard()->setText(text);
		controller->showToast(Spark::Tr(
			"Protected message text copied locally.",
			"Текст защищённого сообщения скопирован локально.",
			"Geschützter Nachrichtentext lokal kopiert."));
		return;
	}

	auto msg = Api::MessageToSend(makeAction());
	msg.textWithTags = TextWithTags{ text };
	session.api().sendMessage(std::move(msg));
	controller->showToast(sendToCurrent
		? Spark::Tr(
			"Re-sent text locally to chat.",
			"Текст повторно отправлен в чат локально.",
			"Text lokal erneut in den Chat gesendet.")
		: Spark::Tr(
			"Saved text copy to Saved Messages.",
			"Копия текста сохранена в Избранное.",
			"Textkopie in Gespeicherten Nachrichten gesichert."));
}

} // namespace Spark::Ui

#endif // SPARK_DESKTOP_BUILD
