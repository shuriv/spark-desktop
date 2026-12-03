// Spark Desktop - Wave 2: Multi-Account Unread Inbox , Cross-Account Send
// Code Block Diff , Developer Selection Inspector , and Unified Context Menu.
#include "spark/ui/spark_nextgen_ui.h"

#if defined(SPARK_DESKTOP_BUILD)

#include "spark/features/spark_nextgen.h"
#include "spark/features/spark_power_tools.h"
#include "spark/features/spark_unified_inbox.h"
#include "spark/spark_i18n.h"
#include "spark/spark_settings.h"
#include "spark/ui/command_palette_box.h"
#include "spark/ui/plugin_settings_box.h"
#include "spark/ui/revisions_box.h"
#include "spark/ui/spark_power_boxes.h"
#include "spark/ui/spark_v3_vault_cart.h"

#include "api/api_common.h"
#include "api/api_sending.h"
#include "apiwrap.h"
#include "base/unixtime.h"
#include "base/weak_ptr.h"
#include "boxes/abstract_box.h"
#include "core/application.h"
#include "data/data_channel.h"
#include "data/data_chat.h"
#include "data/data_document.h"
#include "data/data_document_media.h"
#include "data/data_file_click_handler.h"
#include "data/data_media_types.h"
#include "data/data_peer.h"
#include "data/data_photo.h"
#include "data/data_photo_media.h"
#include "data/data_session.h"
#include "data/data_user.h"
#include "dialogs/dialogs_indexed_list.h"
#include "dialogs/dialogs_row.h"
#include "history/history.h"
#include "history/history_item.h"
#include "main/main_account.h"
#include "main/main_domain.h"
#include "main/main_session.h"
#include "settings/settings_common.h"
#include "storage/localimageloader.h"
#include "storage/storage_media_prepare.h"
#include "ui/chat/attach/attach_prepare.h"
#include "ui/image/image.h"
#include "ui/layers/generic_box.h"
#include "ui/painter.h"
#include "ui/rp_widget.h"
#include "ui/text/text_entity.h"
#include "ui/toast/toast.h"
#include "ui/vertical_list.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/checkbox.h"
#include "ui/widgets/fields/input_field.h"
#include "spark/ui/spark_ui_helpers.h"
#include "ui/widgets/labels.h"
#include "ui/widgets/menu/menu_action.h"
#include "ui/widgets/popup_menu.h"
#include "ui/wrap/slide_wrap.h"
#include "ui/wrap/vertical_layout.h"
#include "window/window_controller.h"
#include "window/window_session_controller.h"
#include "styles/style_boxes.h"
#include "styles/style_dialogs.h"
#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "styles/style_settings.h"
#include "styles/style_widgets.h"

#include <QtCore/QDateTime>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QRegularExpression>
#include <QtCore/QStringDecoder>
#include <QtCore/QUrl>
#include <QtGui/QClipboard>
#include <QtGui/QFontMetrics>
#include <QtGui/QGuiApplication>
#include <QtGui/QImage>
#include <QtGui/QLinearGradient>
#include <QtGui/QMouseEvent>
#include <QtGui/QPainter>
#include <QtGui/QPainterPath>

#include <algorithm>
#include <cmath>
#include <vector>

namespace Spark::Ui {
namespace {

constexpr int kMaxInboxRows = 160;

void ShowBoxOrGlobal(
		Window::SessionController *controller,
		object_ptr<::Ui::BoxContent> box) {
	if (controller) {
		controller->show(std::move(box), ::Ui::LayerOption::KeepOther);
	} else {
		::Ui::show(std::move(box), ::Ui::LayerOption::KeepOther);
	}
}

void ShowToastSafe(
		Window::SessionController *controller,
		const QString &text) {
	if (controller) {
		controller->showToast(text);
	} else if (Core::IsAppLaunched()) {
		if (const auto active = Core::App().activeWindow()) {
			active->showToast(text);
			return;
		}
		::Ui::Toast::Show(text);
	} else {
		::Ui::Toast::Show(text);
	}
}

struct CodeBlockItem {
	QString language;
	QString code;
};

[[nodiscard]] std::vector<CodeBlockItem> ExtractCodeBlocks(
		not_null<HistoryItem*> item) {
	std::vector<CodeBlockItem> result;
	const auto &original = item->originalText();
	if (original.text.isEmpty() || original.entities.empty()) {
		return result;
	}
	for (const auto &entity : original.entities) {
		if (entity.type() == EntityType::Pre
			|| entity.type() == EntityType::Code) {
			const auto slice = original.text.mid(
				entity.offset(),
				entity.length());
			if (!slice.isEmpty()) {
				result.push_back({
					.language = entity.data(),
					.code = slice,
				});
			}
		}
	}
	return result;
}

[[nodiscard]] bool HasInspectorCandidate(
		not_null<HistoryItem*> item,
		const QString &selectedText) {
	if (!selectedText.trimmed().isEmpty()) {
		return true;
	}
	const auto &original = item->originalText();
	for (const auto &entity : original.entities) {
		if (entity.type() == EntityType::Pre
			|| entity.type() == EntityType::Code) {
			return true;
		}
	}
	const auto trimmed = original.text.trimmed();
	if (trimmed.isEmpty()) {
		return false;
	}
	if ((trimmed.contains(QLatin1Char('{')) && trimmed.contains(QLatin1Char('}')))
		|| (trimmed.contains(QLatin1Char('[')) && trimmed.contains(QLatin1Char(']')))) {
		return true;
	}
	static const QRegularExpression kJwtOrEpochOrPct(
		u"eyJ[A-Za-z0-9_-]+\\.[A-Za-z0-9_-]+\\.[A-Za-z0-9_-]*|\\b\\d{10}(?:\\d{3})?\\b|%[0-9A-Fa-f]{2}"_q);
	return kJwtOrEpochOrPct.match(trimmed).hasMatch();
}

[[nodiscard]] int ActiveSessionsCount() {
	if (!Core::IsAppLaunched()) {
		return 0;
	}
	int count = 0;
	for (const auto &entry : Core::App().domain().accounts()) {
		if (entry.account && entry.account->sessionExists()) {
			++count;
		}
	}
	return count;
}

[[nodiscard]] bool HasSaveableMedia(not_null<HistoryItem*> item) {
	const auto media = item->media();
	if (!media) {
		return false;
	}
	return (media->photo() && !media->photo()->isNull())
		|| (media->document() && !media->document()->isNull());
}

[[nodiscard]] QString AccountDisplayLabel(not_null<Main::Session*> session) {
	const auto user = session->user();
	const auto uname = user->username();
	return uname.isEmpty()
		? user->name()
		: u"%1 (@%2)"_q.arg(user->name(), uname);
}

[[nodiscard]] std::optional<QString> TryDecodePrintableUtf8(
		const QByteArray &bytes) {
	if (bytes.isEmpty()) {
		return std::nullopt;
	}
	QStringDecoder decoder(QStringDecoder::Utf8, QStringDecoder::Flag::Stateless);
	const QString decoded = decoder.decode(bytes);
	if (decoder.hasError() || decoded.isEmpty()) {
		return std::nullopt;
	}
	for (const QChar ch : decoded) {
		if (ch == QChar::ReplacementCharacter) {
			return std::nullopt;
		}
		if (!ch.isPrint()
			&& ch != QLatin1Char('\n')
			&& ch != QLatin1Char('\r')
			&& ch != QLatin1Char('\t')) {
			return std::nullopt;
		}
	}
	return decoded;
}

[[nodiscard]] QString FormatRelativeDelta(qint64 deltaSecs) {
	const bool future = (deltaSecs < 0);
	qint64 absSec = future ? -deltaSecs : deltaSecs;
	if (absSec < 60) {
		return future
			? Spark::Tr("in %1s", "через %1 с", "in %1 s").arg(absSec)
			: Spark::Tr("%1s ago", "%1 с назад", "vor %1 s").arg(absSec);
	}
	const qint64 days = absSec / 86400;
	absSec %= 86400;
	const qint64 hours = absSec / 3600;
	absSec %= 3600;
	const qint64 mins = absSec / 60;
	QStringList parts;
	if (days > 0) {
		parts.push_back(Spark::Tr("%1d", "%1 д", "%1 T").arg(days));
	}
	if (hours > 0) {
		parts.push_back(Spark::Tr("%1h", "%1 ч", "%1 Std").arg(hours));
	}
	if (mins > 0 && days == 0) {
		parts.push_back(Spark::Tr("%1m", "%1 мин", "%1 Min").arg(mins));
	}
	const auto joined = parts.join(QLatin1Char(' '));
	return future
		? Spark::Tr("in %1", "через %1", "in %1").arg(joined)
		: Spark::Tr("%1 ago", "%1 назад", "vor %1").arg(joined);
}

[[nodiscard]] QString FormatEpochSummary(qint64 rawValue, bool isMillis) {
	const qint64 secs = isMillis ? (rawValue / 1000) : rawValue;
	const auto dt = isMillis
		? QDateTime::fromMSecsSinceEpoch(rawValue)
		: QDateTime::fromSecsSinceEpoch(secs);
	const auto localText = dt.toLocalTime().toString(u"yyyy-MM-dd HH:mm:ss t"_q);
	const auto utcIso = dt.toUTC().toString(
		isMillis ? Qt::ISODateWithMs : Qt::ISODate);
	const auto nowSecs = QDateTime::currentSecsSinceEpoch();
	const auto deltaText = FormatRelativeDelta(nowSecs - secs);
	return Spark::Tr(
		"Value: %1 (%2)\nLocal: %3\nUTC: %4\nRelative: %5",
		"Значение: %1 (%2)\nЛокальное: %3\nUTC: %4\nОтносительно: %5",
		"Wert: %1 (%2)\nLokal: %3\nUTC: %4\nRelativ: %5")
		.arg(QString::number(rawValue))
		.arg(isMillis
			? Spark::Tr("ms", "мс", "ms")
			: Spark::Tr("sec", "сек", "Sek"))
		.arg(localText)
		.arg(utcIso)
		.arg(deltaText);
}

void SendItemCopyToSession(
		Window::SessionController *sourceController,
		not_null<HistoryItem*> item,
		not_null<Main::Session*> targetSession,
		not_null<PeerData*> targetPeer,
		const QString &accountTitle,
		const QString &targetLabel) {
	const auto targetHistory = targetSession->data().history(targetPeer);
	auto action = Api::SendAction(targetHistory);
	action.clearDraft = false;

	const auto &original = item->originalText();
	TextWithTags textWithTags{
		original.text,
		TextUtilities::ConvertEntitiesToTextTags(original.entities),
	};

	const auto media = item->media();
	if (media) {
		if (const auto photo = media->photo(); photo && !photo->isNull()) {
			const auto photoMedia = photo->createMediaView();
			const auto large = photoMedia
				? photoMedia->image(Data::PhotoSize::Large)
				: nullptr;
			if (!photoMedia || !photoMedia->loaded() || !large || large->isNull()) {
				photo->load(item->fullId());
				ShowToastSafe(
					sourceController,
					Spark::Tr(
						"Downloading photo to local cache — try again in a moment.",
						"Загрузка фото в локальный кэш — повторите через секунду.",
						"Foto wird in den lokalen Cache geladen — gleich erneut versuchen."));
				return;
			}
			auto list = ::Storage::PrepareMediaFromImage(
				large->original(),
				photoMedia->imageBytes(Data::PhotoSize::Large),
				st::sendMediaPreviewSize);
			if (list.files.empty()) {
				ShowToastSafe(
					sourceController,
					Spark::Tr(
						"Could not prepare photo for cross-account send.",
						"Не удалось подготовить фото для отправки с другого аккаунта.",
						"Foto konnte nicht für den kontoübergreifenden Versand vorbereitet werden."));
				return;
			}
			if (!textWithTags.text.isEmpty()) {
				list.files.front().caption = std::move(textWithTags);
			}
			list.files.front().sendLargePhotos = true;
			targetSession->api().sendFiles(
				std::move(list),
				SendMediaType::Photo,
				nullptr,
				action);
			ShowToastSafe(
				sourceController,
				Spark::Tr(
					"Sent photo copy via %1 to %2.",
					"Копия фото отправлена через %1 в %2.",
					"Fotokopie über %1 an %2 gesendet.")
					.arg(accountTitle, targetLabel));
			return;
		}

		if (const auto doc = media->document(); doc && !doc->isNull()) {
			const auto docMedia = doc->createMediaView();
			const auto localPath = doc->filepath(true);
			const auto cachedBytes = docMedia ? docMedia->bytes() : QByteArray();
			const auto hasFile = !localPath.isEmpty()
				&& QFileInfo::exists(localPath);
			const auto hasBytes = !cachedBytes.isEmpty();

			if (!hasFile && !hasBytes) {
				doc->save(item->fullId(), QString());
				ShowToastSafe(
					sourceController,
					Spark::Tr(
						"Downloading media to local cache — try again in a moment.",
						"Загрузка файла в локальный кэш — повторите через секунду.",
						"Medien werden in den lokalen Cache geladen — gleich erneut versuchen."));
				return;
			}

			::Ui::PreparedList list;
			if (hasFile) {
				list = ::Storage::PrepareMediaList(
					QStringList{ localPath },
					st::sendMediaPreviewSize,
					targetSession->premium());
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
				ShowToastSafe(
					sourceController,
					Spark::Tr(
						"Could not prepare media for cross-account send.",
						"Не удалось подготовить файл для отправки с другого аккаунта.",
						"Medien konnten nicht für den kontoübergreifenden Versand vorbereitet werden."));
				return;
			}
			if (!textWithTags.text.isEmpty()) {
				list.files.front().caption = std::move(textWithTags);
			}
			const auto sendType = doc->isVoiceMessage()
				? SendMediaType::Audio
				: doc->isVideoMessage()
				? SendMediaType::Round
				: SendMediaType::File;
			targetSession->api().sendFiles(
				std::move(list),
				sendType,
				nullptr,
				action);
			ShowToastSafe(
				sourceController,
				Spark::Tr(
					"Sent media copy via %1 to %2.",
					"Копия файла отправлена через %1 в %2.",
					"Medienkopie über %1 an %2 gesendet.")
					.arg(accountTitle, targetLabel));
			return;
		}
	}

	if (textWithTags.text.trimmed().isEmpty()) {
		ShowToastSafe(
			sourceController,
			Spark::Tr(
				"This message has no text or cached media to send.",
				"В этом сообщении нет текста или кэшированных медиа для отправки.",
				"Diese Nachricht hat keinen Text und keine zwischengespeicherten Medien."));
		return;
	}

	auto msg = Api::MessageToSend(action);
	msg.textWithTags = std::move(textWithTags);
	targetSession->api().sendMessage(std::move(msg));
	ShowToastSafe(
		sourceController,
		Spark::Tr(
			"Sent copy via %1 to %2.",
			"Копия отправлена через %1 в %2.",
			"Kopie über %1 an %2 gesendet.")
			.arg(accountTitle, targetLabel));
}

} // namespace

namespace {

class UnifiedInboxCanvas final : public ::Ui::RpWidget {
public:
	using ClickCallback = Fn<void(const Spark::UnifiedInbox::InboxEntry &)>;

	UnifiedInboxCanvas(QWidget *parent, ClickCallback onClick)
	: ::Ui::RpWidget(parent)
	, _onClick(std::move(onClick)) {
		setMouseTracking(true);
		setCursor(style::cur_pointer);
	}

	void setEntries(
			QVector<Spark::UnifiedInbox::InboxEntry> entries,
			bool hadAnyBeforeFilter,
			bool showAccountTags) {
		_entries = std::move(entries);
		_hadAnyBeforeFilter = hadAnyBeforeFilter;
		_showAccountTags = showAccountTags;
		_hovered = -1;
		const int rowH = style::ConvertScale(60);
		const int totalH = _entries.isEmpty()
			? style::ConvertScale(112)
			: (_entries.size() * rowH + style::ConvertScale(8));
		setMinimumHeight(totalH);
		resize(width(), totalH);
		update();
	}

protected:
	void paintEvent(QPaintEvent *) override {
		QPainter p(this);
		PainterHighQualityEnabler hq(p);
		p.setRenderHint(QPainter::SmoothPixmapTransform, true);

		const int padX = style::ConvertScale(10);
		const int rowW = std::max(style::ConvertScale(160), width() - padX * 2);

		if (_entries.isEmpty()) {
			const QRect emptyCard(padX + style::ConvertScale(6), style::ConvertScale(10), rowW - style::ConvertScale(12), style::ConvertScale(88));
			QColor bg = st::windowBgOver->c;
			bg.setAlpha(150);
			p.setPen(Qt::NoPen);
			p.setBrush(bg);
			p.drawRoundedRect(emptyCard, style::ConvertScale(12), style::ConvertScale(12));

			QFont titleF = font();
			titleF.setPointSizeF(10.0);
			titleF.setWeight(QFont::DemiBold);
			p.setFont(titleF);
			p.setPen(st::windowFg->c);
			const auto title = _hadAnyBeforeFilter
				? Spark::Tr("No matching unread chats", "Нет совпадений по фильтру", "Keine passenden Chats")
				: Spark::Tr("All caught up", "Всё прочитано", "Alles gelesen");
			p.drawText(
				QRect(emptyCard.left() + 16, emptyCard.top() + 18, emptyCard.width() - 32, 24),
				Qt::AlignCenter,
				title);

			QFont subF = font();
			subF.setPointSizeF(8.8);
			p.setFont(subF);
			p.setPen(st::windowSubTextFg->c);
			const auto sub = _hadAnyBeforeFilter
				? Spark::Tr("Try clearing your search or changing filters.", "Очистите поиск или измените фильтры.", "Suche leeren oder Filter ändern.")
				: Spark::Tr("Zero unread messages right now.", "Сейчас нет непрочитанных сообщений.", "Keine ungelesenen Nachrichten.");
			p.drawText(
				QRect(emptyCard.left() + 16, emptyCard.top() + 46, emptyCard.width() - 32, 24),
				Qt::AlignCenter,
				sub);
			return;
		}

		const int rowH = style::ConvertScale(60);
		const int radius = style::ConvertScale(10);
		const int avatarD = style::ConvertScale(42);

		QFont titleFont = font();
		titleFont.setPointSizeF(9.8);
		titleFont.setWeight(QFont::DemiBold);
		const QFontMetrics titleFm(titleFont);

		QFont previewFont = font();
		previewFont.setPointSizeF(8.9);
		const QFontMetrics previewFm(previewFont);

		QFont metaFont = font();
		metaFont.setPointSizeF(7.8);
		metaFont.setWeight(QFont::Medium);
		const QFontMetrics metaFm(metaFont);

		QFont badgeFont = font();
		badgeFont.setPointSizeF(7.8);
		badgeFont.setWeight(QFont::DemiBold);
		const QFontMetrics badgeFm(badgeFont);

		static const QColor kFallbackPalette[] = {
			QColor(0xE1, 0x70, 0x76),
			QColor(0x7B, 0xC8, 0x62),
			QColor(0xE5, 0xA8, 0x4B),
			QColor(0x65, 0xAA, 0xDD),
			QColor(0xA6, 0x95, 0xE7),
			QColor(0xEE, 0x7A, 0xAE),
			QColor(0x6E, 0xC9, 0xCB),
		};

		for (int i = 0; i < _entries.size(); ++i) {
			const auto &e = _entries[i];
			const QRect row(padX, i * rowH + style::ConvertScale(2), rowW, rowH);
			const bool hovered = (i == _hovered);

			if (hovered) {
				p.setPen(Qt::NoPen);
				p.setBrush(st::windowBgOver->c);
				p.drawRoundedRect(row, radius, radius);
			}

			// Circular peer avatar (real Telegram userpic when loaded, tasteful gradient fallback otherwise)
			const QRect avatarRect(
				row.left() + style::ConvertScale(10),
				row.top() + (row.height() - avatarD) / 2,
				avatarD,
				avatarD);

			if (!e.peerAvatar.isNull()) {
				p.save();
				QPainterPath clip;
				clip.addEllipse(QRectF(avatarRect));
				p.setClipPath(clip);
				p.drawImage(avatarRect, e.peerAvatar);
				p.restore();
			} else {
				const auto &baseCol = kFallbackPalette[
					static_cast<size_t>(e.peerId) % std::size(kFallbackPalette)];
				QLinearGradient grad(avatarRect.topLeft(), avatarRect.bottomRight());
				grad.setColorAt(0.0, baseCol.lighter(118));
				grad.setColorAt(1.0, baseCol.darker(108));
				p.setPen(Qt::NoPen);
				p.setBrush(grad);
				p.drawEllipse(avatarRect);

				QFont initFont = titleFont;
				initFont.setPointSizeF(10.5);
				p.setFont(initFont);
				p.setPen(Qt::white);
				p.drawText(avatarRect, Qt::AlignCenter, e.peerInitials);
			}

			// Subtle account color indicator dot only when multiple accounts exist
			if (_showAccountTags) {
				const int dotD = style::ConvertScale(11);
				const QRect dotRect(
					avatarRect.right() - dotD + style::ConvertScale(2),
					avatarRect.bottom() - dotD + style::ConvertScale(2),
					dotD,
					dotD);
				p.setPen(QPen(hovered ? st::windowBgOver->c : st::windowBg->c, 2.0));
				p.setBrush(e.accountChipColor);
				p.drawEllipse(dotRect);
			}

			// Text column bounds
			const int textLeft = avatarRect.right() + style::ConvertScale(12);
			const int rightPad = style::ConvertScale(10);
			const int row1Y = row.top() + style::ConvertScale(9);
			const int row1H = style::ConvertScale(20);
			const int row2Y = row.top() + style::ConvertScale(32);
			const int row2H = style::ConvertScale(20);

			// Top-right timestamp
			int row1Right = row.right() - rightPad;
			if (!e.timeText.isEmpty()) {
				const int timeW = metaFm.horizontalAdvance(e.timeText) + 4;
				p.setFont(metaFont);
				p.setPen(st::windowSubTextFg->c);
				p.drawText(
					QRect(row1Right - timeW, row1Y, timeW, row1H),
					Qt::AlignRight | Qt::AlignVCenter,
					e.timeText);
				row1Right -= (timeW + style::ConvertScale(8));
			}

			// Optional subtle account pill only when > 1 account signed in
			const auto chipText = e.accountShortTag.isEmpty() ? e.accountName : e.accountShortTag;
			const int chipW = _showAccountTags
				? std::min(style::ConvertScale(88), metaFm.horizontalAdvance(chipText) + style::ConvertScale(12))
				: 0;
			const int titleMaxW = std::max(
				style::ConvertScale(60),
				row1Right - textLeft - (chipW > 0 ? (chipW + style::ConvertScale(8)) : 0));

			p.setFont(titleFont);
			p.setPen(st::windowFg->c);
			const auto elidedTitle = titleFm.elidedText(e.peerTitle, Qt::ElideRight, titleMaxW);
			const int actualTitleW = titleFm.horizontalAdvance(elidedTitle);
			p.drawText(
				QRect(textLeft, row1Y, actualTitleW + 2, row1H),
				Qt::AlignLeft | Qt::AlignVCenter,
				elidedTitle);

			if (_showAccountTags && chipW > 0) {
				const QRect chipRect(
					textLeft + actualTitleW + style::ConvertScale(7),
					row1Y + style::ConvertScale(2),
					chipW,
					style::ConvertScale(16));
				QColor chipBg = e.accountChipColor;
				chipBg.setAlpha(36);
				p.setPen(Qt::NoPen);
				p.setBrush(chipBg);
				p.drawRoundedRect(chipRect, style::ConvertScale(8), style::ConvertScale(8));
				p.setFont(metaFont);
				p.setPen(e.accountChipColor.lighter(125));
				p.drawText(
					chipRect.adjusted(4, 0, -4, 0),
					Qt::AlignCenter,
					metaFm.elidedText(chipText, Qt::ElideRight, std::max(10, chipW - 8)));
			}

			// Bottom-right unread + mention badges
			int row2Right = row.right() - rightPad;
			const auto drawBadgePill = [&](const QString &label, const QColor &bg, const QColor &fg) {
				const int bw = std::max(
					style::ConvertScale(20),
					badgeFm.horizontalAdvance(label) + style::ConvertScale(12));
				const QRect br(row2Right - bw, row2Y + style::ConvertScale(1), bw, style::ConvertScale(19));
				p.setPen(Qt::NoPen);
				p.setBrush(bg);
				p.drawRoundedRect(br, style::ConvertScale(9), style::ConvertScale(9));
				p.setFont(badgeFont);
				p.setPen(fg);
				p.drawText(br, Qt::AlignCenter, label);
				row2Right -= (bw + style::ConvertScale(5));
			};

			if (e.unreadCount > 0) {
				QColor bg = e.muted ? st::dialogsUnreadBgMuted->c : st::dialogsUnreadBg->c;
				QColor fg = st::dialogsUnreadFg->c;
				drawBadgePill(
					e.unreadCount > 999 ? u"999+"_q : QString::number(e.unreadCount),
					bg,
					fg);
			}
			if (e.unreadMentions > 0) {
				drawBadgePill(
					u"@%1"_q.arg(e.unreadMentions),
					st::windowActiveTextFg->c,
					st::windowFgActive->c);
			}

			// Bottom-left preview snippet
			const int previewW = std::max(style::ConvertScale(40), row2Right - textLeft - style::ConvertScale(6));
			p.setFont(previewFont);
			p.setPen(st::windowSubTextFg->c);
			const auto previewText = e.previewText.isEmpty()
				? Spark::Tr("Unread messages", "Непрочитанные сообщения", "Ungelesene Nachrichten")
				: e.previewText;
			p.drawText(
				QRect(textLeft, row2Y, previewW, row2H),
				Qt::AlignLeft | Qt::AlignVCenter,
				previewFm.elidedText(previewText, Qt::ElideRight, previewW));

			// Hairline row separator (Telegram style, aligned to text column)
			if (i + 1 < _entries.size() && !hovered && (_hovered != i + 1)) {
				QColor sep = st::windowSubTextFg->c;
				sep.setAlpha(28);
				p.setPen(QPen(sep, 1.0));
				p.drawLine(textLeft, row.bottom(), row.right() - rightPad, row.bottom());
			}
		}
	}

	void mouseMoveEvent(QMouseEvent *e) override {
		const int idx = indexAt(e->pos());
		if (idx != _hovered) {
			_hovered = idx;
			setCursor(idx >= 0 ? style::cur_pointer : style::cur_default);
			update();
		}
	}

	void leaveEventHook(QEvent *) override {
		if (_hovered != -1) {
			_hovered = -1;
			setCursor(style::cur_default);
			update();
		}
	}

	void mouseReleaseEvent(QMouseEvent *e) override {
		if (e->button() != Qt::LeftButton) {
			return;
		}
		const int idx = indexAt(e->pos());
		if (idx >= 0 && idx < _entries.size() && _onClick) {
			_onClick(_entries[idx]);
		}
	}

private:
	[[nodiscard]] int indexAt(QPoint pt) const {
		if (_entries.isEmpty()) {
			return -1;
		}
		const int rowH = style::ConvertScale(60);
		const int relY = pt.y() - style::ConvertScale(2);
		if (relY < 0) {
			return -1;
		}
		const int idx = relY / rowH;
		if (idx >= 0 && idx < _entries.size()) {
			return idx;
		}
		return -1;
	}

	QVector<Spark::UnifiedInbox::InboxEntry> _entries;
	bool _hadAnyBeforeFilter = false;
	bool _showAccountTags = false;
	int _hovered = -1;
	ClickCallback _onClick;
};

class InboxFilterPills final : public ::Ui::RpWidget {
public:
	struct Pill {
		QString id;
		QString label;
		bool active = false;
	};

	InboxFilterPills(QWidget *parent, Fn<void(const QString &)> onToggle)
	: ::Ui::RpWidget(parent)
	, _onToggle(std::move(onToggle)) {
		setMouseTracking(true);
		setMinimumHeight(style::ConvertScale(34));
		resize(width(), style::ConvertScale(34));
	}

	void setPills(std::vector<Pill> pills) {
		_pills = std::move(pills);
		update();
	}

protected:
	void paintEvent(QPaintEvent *) override {
		QPainter p(this);
		PainterHighQualityEnabler hq(p);

		QFont f = font();
		f.setPointSizeF(8.6);
		f.setWeight(QFont::DemiBold);
		p.setFont(f);
		const QFontMetrics fm(f);

		_rects.clear();
		_rects.reserve(_pills.size());
		int x = style::ConvertScale(16);
		const int h = style::ConvertScale(26);
		const int y = (height() - h) / 2;
		const int gap = style::ConvertScale(7);

		for (int i = 0; i < static_cast<int>(_pills.size()); ++i) {
			const auto &pill = _pills[i];
			const int w = fm.horizontalAdvance(pill.label) + style::ConvertScale(22);
			const QRect r(x, y, w, h);
			_rects.push_back(r);

			const bool hovered = (i == _hovered);
			if (pill.active) {
				p.setPen(Qt::NoPen);
				p.setBrush(st::windowBgActive->c);
				p.drawRoundedRect(r, h / 2.0, h / 2.0);
				p.setPen(st::windowFgActive->c);
			} else {
				QColor bg = hovered ? st::windowBgOver->c : st::windowBgOver->c;
				bg.setAlpha(hovered ? 230 : 140);
				p.setPen(Qt::NoPen);
				p.setBrush(bg);
				p.drawRoundedRect(r, h / 2.0, h / 2.0);
				p.setPen(st::windowSubTextFg->c);
			}
			p.drawText(r, Qt::AlignCenter, pill.label);
			x += w + gap;
		}
	}

	void mouseMoveEvent(QMouseEvent *e) override {
		int hit = -1;
		for (int i = 0; i < static_cast<int>(_rects.size()); ++i) {
			if (_rects[i].contains(e->pos())) {
				hit = i;
				break;
			}
		}
		if (hit != _hovered) {
			_hovered = hit;
			setCursor(hit >= 0 ? style::cur_pointer : style::cur_default);
			update();
		}
	}

	void leaveEventHook(QEvent *) override {
		if (_hovered != -1) {
			_hovered = -1;
			setCursor(style::cur_default);
			update();
		}
	}

	void mouseReleaseEvent(QMouseEvent *e) override {
		if (e->button() != Qt::LeftButton) {
			return;
		}
		for (int i = 0; i < static_cast<int>(_rects.size()); ++i) {
			if (_rects[i].contains(e->pos()) && _onToggle) {
				_onToggle(_pills[i].id);
				return;
			}
		}
	}

private:
	std::vector<Pill> _pills;
	std::vector<QRect> _rects;
	int _hovered = -1;
	Fn<void(const QString &)> _onToggle;
};

} // namespace

void ShowUnifiedUnreadInboxBox(Window::SessionController *controller) {
	if (!Core::IsAppLaunched()) {
		return;
	}
	if (SparkSettings::streamerMode()) {
		ShowToastSafe(
			controller,
			Spark::Tr(
				"Unified Unread Inbox is hidden in Streamer Mode.",
				"Общий инбокс непрочитанного скрыт в режиме стримера.",
				"Vereinter Posteingang ist im Streamer-Modus ausgeblendet."));
		return;
	}

	const AccountId activeAccountId = controller
		? static_cast<AccountId>(controller->session().userId().bare)
		: AccountId(0);

	ShowBoxOrGlobal(
		controller,
		Box([controller, activeAccountId](not_null<::Ui::GenericBox*> box) {
			box->setWidth(style::ConvertScale(460));
			box->setTitle(Spark::TrValue(
				"Unified Inbox",
				"Общий инбокс",
				"Posteingang"));

			struct State {
				Spark::UnifiedInbox::Snapshot snapshot;
				AccountId filterAccountId = 0; // 0 = All Accounts
				bool mentionsOnly = false;
				bool includeMuted = false;
				QString searchNeedle;
				UnifiedInboxCanvas *canvas = nullptr;
				InboxFilterPills *filterPills = nullptr;
				::Ui::FlatLabel *summaryLabel = nullptr;
				::Ui::VerticalLayout *chipsHost = nullptr;
			};
			const auto state = box->lifetime().make_state<State>();
			state->snapshot = Spark::UnifiedInbox::collectSnapshots(
				activeAccountId,
				state->includeMuted,
				kMaxInboxRows);

			const auto container = box->verticalLayout();

			state->summaryLabel = container->add(
				object_ptr<::Ui::FlatLabel>(container, QString(), st::boxDividerLabel),
				QMargins(style::ConvertScale(18), 0, style::ConvertScale(18), style::ConvertScale(6)));
			state->summaryLabel->setTextColorOverride(st::windowSubTextFg->c);

			const auto filterField = container->add(
				object_ptr<::Ui::InputField>(
					container,
					Spark::Ui::RoundedInputFieldStyle(),
					Spark::TrValue(
						"Search chats or messages...",
						"Поиск по чатам и сообщениям...",
						"Chats oder Nachrichten suchen..."),
					QString()),
				QMargins(style::ConvertScale(16), 0, style::ConvertScale(16), style::ConvertScale(6)));

			const auto onPillToggle = std::make_shared<Fn<void(const QString &)>>();
			state->filterPills = container->add(
				object_ptr<InboxFilterPills>(container, [onPillToggle](const QString &id) {
					if (*onPillToggle) {
						(*onPillToggle)(id);
					}
				}));

			state->chipsHost = container->add(object_ptr<::Ui::VerticalLayout>(container));
			::Ui::AddSkip(container, style::ConvertScale(4));

			const auto onEntryClicked = [box, controller, activeAccountId](
					const Spark::UnifiedInbox::InboxEntry &entry) {
				box->closeBox();
				if (!Core::IsAppLaunched()) {
					return;
				}
				Main::Account *targetAccount = nullptr;
				for (const auto &accEntry : Core::App().domain().accounts()) {
					if (accEntry.account
						&& accEntry.account->sessionExists()
						&& static_cast<AccountId>(accEntry.account->session().userId().bare) == entry.accountId) {
						targetAccount = accEntry.account.get();
						break;
					}
				}
				if (!targetAccount) {
					return;
				}
				const bool switchingAccount = (activeAccountId != 0 && entry.accountId != activeAccountId);
				Core::App().domain().activate(not_null(targetAccount));
				auto window = Core::App().separateWindowFor(not_null(targetAccount));
				if (!window) {
					window = Core::App().activeWindow();
				}
				if (!window) {
					return;
				}
				if (const auto sc = window->sessionController()
					; sc && &sc->session().account() == targetAccount) {
					sc->showPeerHistory(
						::PeerId(static_cast<uint64>(entry.peerId)),
						::Window::SectionShow::Way::ClearStack,
						ShowAtUnreadMsgId);
					window->activate();
					if (switchingAccount) {
						sc->showToast(Spark::Tr(
							"Switched to %1 -> %2",
							"Переключено на %1 -> %2",
							"Gewechselt zu %1 -> %2").arg(entry.accountShortTag, entry.peerTitle));
					}
				}
			};

			state->canvas = container->add(
				object_ptr<UnifiedInboxCanvas>(container, onEntryClicked));

			const auto syncPills = [state] {
				if (!state->filterPills) {
					return;
				}
				state->filterPills->setPills({
					{ u"all"_q, Spark::Tr("All", "Все", "Alle"), !state->mentionsOnly },
					{ u"mentions"_q, Spark::Tr("@ Mentions", "@ Упоминания", "@ Erwähnungen"), state->mentionsOnly },
					{ u"muted"_q, Spark::Tr("Muted", "Заглушённые", "Stumm"), state->includeMuted },
				});
			};

			const auto refreshView = std::make_shared<Fn<void()>>();
			*refreshView = [box, container, state, syncPills] {
				syncPills();
				const auto needle = state->searchNeedle.trimmed().toLower();
				QVector<Spark::UnifiedInbox::InboxEntry> filtered;
				filtered.reserve(state->snapshot.entries.size());
				for (const auto &e : state->snapshot.entries) {
					if (state->filterAccountId != 0 && e.accountId != state->filterAccountId) {
						continue;
					}
					if (state->mentionsOnly && e.unreadMentions <= 0) {
						continue;
					}
					if (!needle.isEmpty()) {
						const bool match = e.peerTitle.toLower().contains(needle)
							|| e.accountName.toLower().contains(needle)
							|| e.previewText.toLower().contains(needle);
						if (!match) {
							continue;
						}
					}
					filtered.push_back(e);
				}

				const bool multiAccount = state->snapshot.accounts.size() > 1;
				if (multiAccount) {
					state->summaryLabel->setText(Spark::Tr(
						"%1 unread · %2 accounts",
						"%1 непрочитанных · %2 аккаунта(ов)",
						"%1 ungelesen · %2 Konten")
						.arg(filtered.size())
						.arg(state->snapshot.accounts.size()));
				} else {
					state->summaryLabel->setText(Spark::Tr(
						"%1 unread chats",
						"%1 непрочитанных чатов",
						"%1 ungelesene Chats")
						.arg(filtered.size()));
				}
				state->canvas->setEntries(
					std::move(filtered),
					!state->snapshot.entries.isEmpty(),
					multiAccount);
				if (box->width() > 0) {
					container->resizeToWidth(box->width());
				}
			};

			const auto rebuildAccountChips = [container, state, refreshView] {
				while (state->chipsHost->count() > 0) {
					delete state->chipsHost->widgetAt(0);
				}
				if (state->snapshot.accounts.size() <= 1) {
					return;
				}
				const auto accGroup = std::make_shared<::Ui::RadioenumGroup<AccountId>>(
					state->filterAccountId);
				state->chipsHost->add(
					object_ptr<::Ui::Radioenum<AccountId>>(
						state->chipsHost,
						accGroup,
						AccountId(0),
						Spark::Tr(
							"All Accounts (%1)",
							"Все аккаунты (%1)",
							"Alle Konten (%1)").arg(state->snapshot.entries.size()),
						st::defaultCheckbox),
					st::boxRowPadding);
				for (const auto &acc : state->snapshot.accounts) {
					state->chipsHost->add(
						object_ptr<::Ui::Radioenum<AccountId>>(
							state->chipsHost,
							accGroup,
							acc.accountId,
							QStringLiteral("%1 (%2)").arg(acc.displayName).arg(acc.unreadChats),
							st::defaultCheckbox),
						st::boxRowPadding);
				}
				accGroup->setChangedCallback([state, refreshView](AccountId nextId) {
					state->filterAccountId = nextId;
					(*refreshView)();
				});
			};

			*onPillToggle = [state, activeAccountId, rebuildAccountChips, refreshView](const QString &id) {
				if (id == u"all"_q) {
					state->mentionsOnly = false;
					(*refreshView)();
				} else if (id == u"mentions"_q) {
					state->mentionsOnly = !state->mentionsOnly;
					(*refreshView)();
				} else if (id == u"muted"_q) {
					state->includeMuted = !state->includeMuted;
					state->snapshot = Spark::UnifiedInbox::collectSnapshots(
						activeAccountId,
						state->includeMuted,
						kMaxInboxRows);
					rebuildAccountChips();
					(*refreshView)();
				}
			};

			filterField->changes(
			) | rpl::on_next([state, filterField, refreshView] {
				state->searchNeedle = filterField->getLastText();
				(*refreshView)();
			}, filterField->lifetime());

			rebuildAccountChips();
			(*refreshView)();

			box->addButton(
				Spark::TrValue("Close", "Закрыть", "Schließen"),
				[box] { box->closeBox(); });
		}));
}

void ShowSendViaAnotherAccountBox(
		Window::SessionController *controller,
		HistoryItem *item) {
	if (!controller || !item || !Core::IsAppLaunched()) {
		return;
	}
	if (SparkSettings::streamerMode()) {
		ShowToastSafe(
			controller,
			Spark::Tr(
				"Cross-account send is disabled in Streamer Mode.",
				"Отправка с другого аккаунта отключена в режиме стримера.",
				"Kontoübergreifender Versand ist im Streamer-Modus deaktiviert."));
		return;
	}

	struct TargetAccountEntry {
		base::weak_ptr<Main::Account> accountWeak;
		QString accountTitle;
		::PeerId cachedPublicPeerId = 0;
		QString cachedPublicPeerTitle;
		QString sourceUsername;
	};

	const auto &currentSession = controller->session();
	const auto sourcePeer = item->history()->peer;
	const auto sourceUsername = sourcePeer->username();

	std::vector<TargetAccountEntry> targets;
	for (const auto &entry : Core::App().domain().accounts()) {
		if (!entry.account || !entry.account->sessionExists()) {
			continue;
		}
		auto &other = entry.account->session();
		if (&other == &currentSession) {
			continue;
		}
		::PeerId cachedPeerId = 0;
		QString cachedPeerTitle;
		if (!sourceUsername.isEmpty()) {
			if (const auto resolved = other.data().peerByUsername(sourceUsername)) {
				cachedPeerId = resolved->id;
				cachedPeerTitle = resolved->name();
			}
		}
		targets.push_back({
			.accountWeak = base::make_weak(entry.account.get()),
			.accountTitle = AccountDisplayLabel(&other),
			.cachedPublicPeerId = cachedPeerId,
			.cachedPublicPeerTitle = cachedPeerTitle,
			.sourceUsername = sourceUsername,
		});
	}

	if (targets.empty()) {
		ShowToastSafe(
			controller,
			Spark::Tr(
				"No other active accounts are logged in.",
				"Нет других активных аккаунтов.",
				"Keine weiteren aktiven Konten angemeldet."));
		return;
	}

	const auto controllerWeak = base::make_weak(controller);
	const auto itemId = item->fullId();
	auto preview = item->notificationText().text.simplified();
	if (preview.size() > 140) {
		preview = preview.left(137) + u"..."_q;
	}

	ShowBoxOrGlobal(
		controller,
		Box([targets = std::move(targets), controllerWeak, itemId, preview](
				not_null<::Ui::GenericBox*> box) {
			box->setWidth(st::boxWideWidth);
			box->setTitle(Spark::TrValue(
				"Send via Another Account",
				"Отправить с другого аккаунта",
				"Über anderes Konto senden"));

			const auto container = box->verticalLayout();
			if (!preview.isEmpty()) {
				const auto info = container->add(
					object_ptr<::Ui::FlatLabel>(
						container,
						preview,
						st::defaultFlatLabel),
					st::boxRowPadding);
				info->setTextColorOverride(st::windowSubTextFg->c);
				::Ui::AddSkip(container, st::boxLittleSkip);
			}

			::Ui::AddSubsectionTitle(
				container,
				Spark::TrValue(
					"Choose target account & destination",
					"Выберите аккаунт и получателя",
					"Zielkonto & Empfänger wählen"));

			for (const auto &target : targets) {
				const auto accountWeak = target.accountWeak;
				const auto accountTitle = target.accountTitle;

				const auto savedBtn = ::Settings::AddButtonWithIcon(
					container,
					rpl::single(Spark::Tr(
						"%1 · Saved Messages",
						"%1 · Избранное",
						"%1 · Gespeichertes").arg(accountTitle)),
					st::settingsButton,
					{ &st::menuIconSavedMessages });
				savedBtn->setClickedCallback([=] {
					const auto strongCtrl = controllerWeak.get();
					const auto accountStrong = accountWeak.get();
					if (!strongCtrl || !accountStrong || !accountStrong->sessionExists()) {
						box->closeBox();
						return;
					}
					const auto liveItem = strongCtrl->session().data().message(itemId);
					if (!liveItem) {
						ShowToastSafe(
							strongCtrl,
							Spark::Tr(
								"Original message is no longer available.",
								"Исходное сообщение больше недоступно.",
								"Ursprüngliche Nachricht ist nicht mehr verfügbar."));
						box->closeBox();
						return;
					}
					auto &otherSession = accountStrong->session();
					SendItemCopyToSession(
						strongCtrl,
						liveItem,
						&otherSession,
						otherSession.user(),
						accountTitle,
						Spark::Tr("Saved Messages", "Избранное", "Gespeichertes"));
					box->closeBox();
				});

				if (target.cachedPublicPeerId != 0) {
					const auto peerId = target.cachedPublicPeerId;
					const auto peerTitle = target.cachedPublicPeerTitle;
					const auto uname = target.sourceUsername;
					const auto directBtn = ::Settings::AddButtonWithIcon(
						container,
						rpl::single(Spark::Tr(
							"%1 · Direct to @%2 (%3)",
							"%1 · Напрямую в @%2 (%3)",
							"%1 · Direkt an @%2 (%3)")
							.arg(accountTitle, uname, peerTitle)),
						st::settingsButton,
						{ &st::menuIconSend });
					directBtn->setClickedCallback([=] {
						const auto strongCtrl = controllerWeak.get();
						const auto accountStrong = accountWeak.get();
						if (!strongCtrl || !accountStrong || !accountStrong->sessionExists()) {
							box->closeBox();
							return;
						}
						const auto liveItem = strongCtrl->session().data().message(itemId);
						if (!liveItem) {
							ShowToastSafe(
								strongCtrl,
								Spark::Tr(
									"Original message is no longer available.",
									"Исходное сообщение больше недоступно.",
									"Ursprüngliche Nachricht ist nicht mehr verfügbar."));
							box->closeBox();
							return;
						}
						auto &otherSession = accountStrong->session();
						const auto resolvedPeer = otherSession.data().peerLoaded(peerId);
						if (!resolvedPeer) {
							ShowToastSafe(
								strongCtrl,
								Spark::Tr(
									"Target peer is no longer cached in that account.",
									"Чат больше не найден в кэше выбранного аккаунта.",
									"Ziel-Chat ist in diesem Konto nicht mehr zwischengespeichert."));
							box->closeBox();
							return;
						}
						SendItemCopyToSession(
							strongCtrl,
							liveItem,
							&otherSession,
							resolvedPeer,
							accountTitle,
							u"@"_q + uname);
						box->closeBox();
					});
				}
			}

			box->addButton(
				Spark::TrValue("Cancel", "Отмена", "Abbrechen"),
				[box] { box->closeBox(); });
		}));
}

void ShowCodeBlockDiffBox(
		Window::SessionController *controller,
		const QString &leftCode,
		const QString &leftLabel,
		const QString &rightCode,
		const QString &rightLabel) {
	const auto diff = ComputeLcsDiff(leftCode, rightCode);
	const auto unified = RenderUnifiedDiff(diff);
	int addedCount = 0;
	int removedCount = 0;
	for (const auto &line : diff) {
		if (line.kind == '+') {
			++addedCount;
		} else if (line.kind == '-') {
			++removedCount;
		}
	}

	const auto headerDiff = u"--- %1\n+++ %2\n%3"_q.arg(
		leftLabel.isEmpty() ? u"left"_q : leftLabel,
		rightLabel.isEmpty() ? u"right"_q : rightLabel,
		unified);

	const auto controllerWeak = controller
		? base::make_weak(controller)
		: base::weak_ptr<Window::SessionController>();

	ShowBoxOrGlobal(
		controller,
		Box([=](not_null<::Ui::GenericBox*> box) {
			box->setWidth(st::boxWideWidth);
			box->setTitle(Spark::TrValue(
				"Code Block Diff Viewer",
				"Сравнение блоков кода",
				"Codeblock-Diff-Ansicht"));

			const auto container = box->verticalLayout();
			const auto meta = container->add(
				object_ptr<::Ui::FlatLabel>(
					container,
					Spark::Tr(
						"Left: %1\nRight: %2\n+%3 added · -%4 removed",
						"Слева: %1\nСправа: %2\n+%3 добавлено · -%4 удалено",
						"Links: %1\nRechts: %2\n+%3 hinzugefügt · -%4 entfernt")
						.arg(leftLabel, rightLabel)
						.arg(addedCount)
						.arg(removedCount),
					st::defaultFlatLabel),
				st::boxRowPadding);
			meta->setTextColorOverride(st::windowSubTextFg->c);
			meta->setSelectable(true);
			::Ui::AddSkip(container, st::boxLittleSkip);
			::Ui::AddDivider(container);
			::Ui::AddSkip(container, st::boxLittleSkip);

			if (diff.isEmpty()) {
				const auto emptyLbl = container->add(
					object_ptr<::Ui::FlatLabel>(
						container,
						Spark::TrValue(
							"Both code blocks are empty.",
							"Оба блока кода пусты.",
							"Beide Codeblöcke sind leer."),
						st::boxLabel),
					st::boxRowPadding);
				emptyLbl->setTextColorOverride(st::windowSubTextFg->c);
			} else {
				int idx = 0;
				while (idx < diff.size()) {
					const char kind = diff[idx].kind;
					QStringList grouped;
					while (idx < diff.size() && diff[idx].kind == kind) {
						const auto prefix = (kind == '+')
							? u"+ "_q
							: (kind == '-')
							? u"- "_q
							: u"  "_q;
						grouped.push_back(prefix + diff[idx].text);
						++idx;
					}
					const auto lbl = container->add(
						object_ptr<::Ui::FlatLabel>(
							container,
							grouped.join(QLatin1Char('\n')),
							st::boxLabel),
						st::boxRowPadding);
					lbl->setSelectable(true);
					if (kind == '+') {
						lbl->setTextColorOverride(st::boxTextFgGood->c);
					} else if (kind == '-') {
						lbl->setTextColorOverride(st::boxTextFgError->c);
					} else {
						lbl->setTextColorOverride(st::windowSubTextFg->c);
					}
				}
			}

			box->addLeftButton(
				Spark::TrValue(
					"Copy Unified Diff",
					"Копировать Unified Diff",
					"Unified Diff kopieren"),
				[=] {
					QGuiApplication::clipboard()->setText(headerDiff);
					ShowToastSafe(
						controllerWeak.get(),
						Spark::Tr(
							"Unified diff copied to clipboard.",
							"Unified Diff скопирован в буфер обмена.",
							"Unified Diff in die Zwischenablage kopiert."));
				});

			box->addButton(
				Spark::TrValue("Close", "Закрыть", "Schließen"),
				[box] { box->closeBox(); });
		}));
}

void ShowDeveloperInspectorBox(
		Window::SessionController *controller,
		const QString &rawText) {
	const auto trimmed = rawText.trimmed();
	if (trimmed.isEmpty()) {
		ShowToastSafe(
			controller,
			Spark::Tr(
				"Nothing selected or found to inspect.",
				"Нечего инспектировать.",
				"Nichts zum Inspizieren ausgewählt oder gefunden."));
		return;
	}

	struct InspectedSection {
		QString title;
		QString body;
		QString copyPayload;
		std::optional<QColor> accent;
	};
	std::vector<InspectedSection> sections;

	// 1. JSON pretty-printer
	bool isJson = false;
	{
		QJsonParseError err;
		const auto doc = QJsonDocument::fromJson(trimmed.toUtf8(), &err);
		if (err.error == QJsonParseError::NoError
			&& (doc.isObject() || doc.isArray())) {
			isJson = true;
			const auto pretty = QString::fromUtf8(
				doc.toJson(QJsonDocument::Indented));
			const auto countText = doc.isObject()
				? Spark::Tr(
					"JSON Object · %1 top-level keys",
					"JSON-объект · %1 ключей верхнего уровня",
					"JSON-Objekt · %1 Schlüssel auf oberster Ebene")
					.arg(doc.object().size())
				: Spark::Tr(
					"JSON Array · %1 elements",
					"JSON-массив · %1 элементов",
					"JSON-Array · %1 Elemente")
					.arg(doc.array().size());
			sections.push_back({
				.title = countText,
				.body = pretty,
				.copyPayload = pretty,
				.accent = st::boxTextFgGood->c,
			});
		}
	}

	// 2. JWT decoder
	bool isJwt = false;
	{
		static const QRegularExpression kJwtPattern(
			u"^([A-Za-z0-9_-]+)\\.([A-Za-z0-9_-]+)\\.([A-Za-z0-9_-]*)$"_q);
		const auto m = kJwtPattern.match(trimmed);
		if (m.hasMatch()) {
			const auto hdrBytes = QByteArray::fromBase64(
				m.captured(1).toLatin1(),
				QByteArray::Base64UrlEncoding);
			const auto payBytes = QByteArray::fromBase64(
				m.captured(2).toLatin1(),
				QByteArray::Base64UrlEncoding);
			QJsonParseError hdrErr;
			QJsonParseError payErr;
			const auto hdrDoc = QJsonDocument::fromJson(hdrBytes, &hdrErr);
			const auto payDoc = QJsonDocument::fromJson(payBytes, &payErr);
			if (hdrErr.error == QJsonParseError::NoError
				&& payErr.error == QJsonParseError::NoError
				&& hdrDoc.isObject()
				&& payDoc.isObject()) {
				isJwt = true;
				const auto payObj = payDoc.object();
				const auto nowSecs = QDateTime::currentSecsSinceEpoch();
				bool expired = false;
				bool notYetValid = false;
				bool hasExp = false;
				QStringList claimTimes;

				const auto formatClaim = [&](const QString &key, const char *label) {
					if (!payObj.contains(key)) {
						return;
					}
					const auto v = payObj.value(key);
					if (!v.isDouble()) {
						return;
					}
					const qint64 secs = static_cast<qint64>(std::llround(v.toDouble()));
					const auto dt = QDateTime::fromSecsSinceEpoch(secs);
					claimTimes.push_back(u"%1: %2 (%3)"_q.arg(
						QString::fromUtf8(label),
						dt.toLocalTime().toString(u"yyyy-MM-dd HH:mm:ss t"_q),
						FormatRelativeDelta(nowSecs - secs)));
					if (key == u"exp"_q) {
						hasExp = true;
						expired = (secs <= nowSecs);
					} else if (key == u"nbf"_q && secs > nowSecs) {
						notYetValid = true;
					}
				};
				formatClaim(u"iat"_q, "iat");
				formatClaim(u"nbf"_q, "nbf");
				formatClaim(u"exp"_q, "exp");

				QString statusBadge;
				std::optional<QColor> statusColor;
				if (hasExp) {
					statusBadge = expired
						? Spark::Tr("[EXPIRED]", "[ИСТЁК]", "[ABGELAUFEN]")
						: notYetValid
						? Spark::Tr("[NOT YET VALID]", "[ЕЩЁ НЕ АКТИВЕН]", "[NOCH NICHT GÜLTIG]")
						: Spark::Tr("[VALID]", "[ДЕЙСТВИТЕЛЕН]", "[GÜLTIG]");
					statusColor = expired
						? st::boxTextFgError->c
						: st::boxTextFgGood->c;
				} else {
					statusBadge = Spark::Tr("[NO EXP]", "[БЕЗ EXP]", "[OHNE EXP]");
				}

				const auto headerPretty = QString::fromUtf8(
					hdrDoc.toJson(QJsonDocument::Indented)).trimmed();
				const auto payloadPretty = QString::fromUtf8(
					payDoc.toJson(QJsonDocument::Indented)).trimmed();
				QString body = u"Header:\n%1\n\nPayload:\n%2"_q.arg(
					headerPretty,
					payloadPretty);
				if (!claimTimes.isEmpty()) {
					body += u"\n\nClaims:\n"_q + claimTimes.join(QLatin1Char('\n'));
				}
				sections.push_back({
					.title = Spark::Tr(
						"JWT Token %1",
						"JWT-токен %1",
						"JWT-Token %1").arg(statusBadge),
					.body = body,
					.copyPayload = payloadPretty,
					.accent = statusColor,
				});
			}
		}
	}

	// 3. Base64 -> UTF-8
	if (!isJwt && !isJson) {
		static const QRegularExpression kB64Pattern(
			u"^[A-Za-z0-9+/_-]{4,}={0,2}$"_q);
		if (kB64Pattern.match(trimmed).hasMatch()) {
			const bool urlSafe = trimmed.contains(QLatin1Char('-'))
				|| trimmed.contains(QLatin1Char('_'));
			const auto decodedBytes = QByteArray::fromBase64(
				trimmed.toLatin1(),
				urlSafe
					? QByteArray::Base64UrlEncoding
					: QByteArray::Base64Encoding);
			if (decodedBytes.size() >= 2 && decodedBytes != trimmed.toUtf8()) {
				if (const auto text = TryDecodePrintableUtf8(decodedBytes)) {
					sections.push_back({
						.title = Spark::Tr(
							"Base64 -> UTF-8 (%1 bytes)",
							"Base64 -> UTF-8 (%1 байт)",
							"Base64 -> UTF-8 (%1 Bytes)").arg(decodedBytes.size()),
						.body = *text,
						.copyPayload = *text,
						.accent = std::nullopt,
					});
				}
			}
		}
	}

	// 4. Hex -> UTF-8
	if (!isJwt && !isJson) {
		QString hexCandidate = trimmed;
		if (hexCandidate.startsWith(u"0x"_q, Qt::CaseInsensitive)) {
			hexCandidate = hexCandidate.mid(2);
		}
		hexCandidate.remove(QLatin1Char(' '));
		static const QRegularExpression kHexPattern(u"^[0-9A-Fa-f]{4,}$"_q);
		if (hexCandidate.size() % 2 == 0
			&& kHexPattern.match(hexCandidate).hasMatch()) {
			const auto hexBytes = QByteArray::fromHex(hexCandidate.toLatin1());
			if (const auto text = TryDecodePrintableUtf8(hexBytes)) {
				sections.push_back({
					.title = Spark::Tr(
						"Hex -> UTF-8 (%1 bytes)",
						"Hex -> UTF-8 (%1 байт)",
						"Hex -> UTF-8 (%1 Bytes)").arg(hexBytes.size()),
					.body = *text,
					.copyPayload = *text,
					.accent = std::nullopt,
				});
			}
		}
	}

	// 5. URL-decoded UTF-8
	{
		static const QRegularExpression kPctPattern(u"%[0-9A-Fa-f]{2}"_q);
		if (kPctPattern.match(trimmed).hasMatch()) {
			const auto unescaped = QUrl::fromPercentEncoding(trimmed.toUtf8());
			if (!unescaped.isEmpty() && unescaped != trimmed) {
				sections.push_back({
					.title = Spark::Tr(
						"URL-Decoded UTF-8",
						"URL-декодированный UTF-8",
						"URL-dekodiertes UTF-8"),
					.body = unescaped,
					.copyPayload = unescaped,
					.accent = std::nullopt,
				});
			}
		}
	}

	// 6. Unix Epoch Timestamps (10-digit sec or 13-digit ms)
	{
		static const QRegularExpression kEpochPattern(u"\\b(\\d{13}|\\d{10})\\b"_q);
		auto it = kEpochPattern.globalMatch(trimmed);
		QStringList seen;
		int count = 0;
		while (it.hasNext() && count < 4) {
			const auto m = it.next();
			const auto token = m.captured(1);
			if (seen.contains(token)) {
				continue;
			}
			bool ok = false;
			const qint64 val = token.toLongLong(&ok);
			if (!ok) {
				continue;
			}
			const bool isMillis = (token.size() == 13);
			seen.push_back(token);
			++count;
			const auto iso = (isMillis
				? QDateTime::fromMSecsSinceEpoch(val)
				: QDateTime::fromSecsSinceEpoch(val))
				.toUTC()
				.toString(isMillis ? Qt::ISODateWithMs : Qt::ISODate);
			sections.push_back({
				.title = Spark::Tr(
					"Unix Epoch Timestamp",
					"Метка времени Unix Epoch",
					"Unix-Zeitstempel"),
				.body = FormatEpochSummary(val, isMillis),
				.copyPayload = iso,
				.accent = std::nullopt,
			});
		}
	}

	if (sections.empty()) {
		const auto byteCount = trimmed.toUtf8().size();
		const auto lineCount = trimmed.count(QLatin1Char('\n')) + 1;
		sections.push_back({
			.title = Spark::Tr(
				"Plain Text Stats",
				"Статистика текста",
				"Klartext-Statistik"),
			.body = Spark::Tr(
				"No structured JSON, JWT, Base64, Hex, URL-encoded text, or Unix epoch detected.\nCharacters: %1 · UTF-8 bytes: %2 · Lines: %3\n\n%4",
				"Не обнаружено JSON, JWT, Base64, Hex, URL-кодирования или Unix-времени.\nСимволов: %1 · Байт UTF-8: %2 · Строк: %3\n\n%4",
				"Kein strukturiertes JSON, JWT, Base64, Hex, URL-Encoding oder Unix-Zeitstempel erkannt.\nZeichen: %1 · UTF-8-Bytes: %2 · Zeilen: %3\n\n%4")
				.arg(trimmed.size())
				.arg(byteCount)
				.arg(lineCount)
				.arg(trimmed.left(600)),
			.copyPayload = trimmed,
			.accent = st::windowSubTextFg->c,
		});
	}

	const auto controllerWeak = controller
		? base::make_weak(controller)
		: base::weak_ptr<Window::SessionController>();

	ShowBoxOrGlobal(
		controller,
		Box([sections = std::move(sections), controllerWeak](
				not_null<::Ui::GenericBox*> box) {
			box->setWidth(st::boxWideWidth);
			box->setTitle(Spark::TrValue(
				"Developer Selection Inspector",
				"Инспектор разработчика",
				"Entwickler-Inspektor"));

			const auto container = box->verticalLayout();
			for (std::size_t i = 0; i < sections.size(); ++i) {
				const auto &sec = sections[i];
				if (i > 0) {
					::Ui::AddSkip(container, st::boxLittleSkip);
					::Ui::AddDivider(container);
					::Ui::AddSkip(container, st::boxLittleSkip);
				}
				::Ui::AddSubsectionTitle(container, rpl::single(sec.title));
				const auto lbl = container->add(
					object_ptr<::Ui::FlatLabel>(
						container,
						sec.body,
						st::boxLabel),
					st::boxRowPadding);
				lbl->setSelectable(true);
				if (sec.accent) {
					lbl->setTextColorOverride(*sec.accent);
				}

				const auto payload = sec.copyPayload;
				const auto copyBtn = ::Settings::AddButtonWithIcon(
					container,
					Spark::TrValue(
						"Copy Decoded Output",
						"Копировать результат",
						"Dekodierte Ausgabe kopieren"),
					st::settingsButtonLight,
					{ &st::menuIconCopy });
				copyBtn->setClickedCallback([controllerWeak, payload] {
					QGuiApplication::clipboard()->setText(payload);
					ShowToastSafe(
						controllerWeak.get(),
						Spark::Tr(
							"Copied decoded output to clipboard.",
							"Результат скопирован в буфер обмена.",
							"Dekodierte Ausgabe in die Zwischenablage kopiert."));
				});
			}

			box->addButton(
				Spark::TrValue("Close", "Закрыть", "Schließen"),
				[box] { box->closeBox(); });
		}));
}

void AddUnifiedSparkContextActions(
		::Ui::PopupMenu *menu,
		Window::SessionController *controller,
		HistoryItem *item,
		const QString &selectedText) {
	if (!menu || !controller || !item || SparkSettings::streamerMode()) {
		return;
	}

	const auto controllerWeak = base::make_weak(controller);
	const auto itemId = item->fullId();

	// 1. Base Spark message actions (Transcribe Voice, Spark AI, Repeat (+1), Revisions, Details, Plugins)
	AddSparkMessageContextActions(menu, controller, item);

	// 2. Replace Repeat (+1) handler for protected/non-forwardable items
	const auto isProtected = item->forbidsForward()
		|| item->forbidsSaving()
		|| !item->history()->peer->allowsForwarding()
		|| item->isTtlCoveredMedia()
		|| item->isEphemeral()
		|| (item->ttlDestroyAt() > 0);
	if (!item->allowsForward() || isProtected) {
		const auto repeatLabel = Spark::Tr(
			"Repeat (+1)",
			"Повторить (+1)",
			"Wiederholen (+1)");
		const auto &actions = menu->actions();
		for (auto i = 0; i != int(actions.size()); ++i) {
			const auto actionText = actions[i]->text();
			if (actionText == repeatLabel || actionText == u"Repeat (+1)"_q) {
				menu->removeAction(i);
				auto repeatAct = ::Ui::Menu::CreateAction(
					menu->menu(),
					repeatLabel,
					[controllerWeak, itemId] {
						if (const auto strong = controllerWeak.get()) {
							if (const auto live = strong->session().data().message(itemId)) {
								SaveOrResendProtectedItemLocally(strong, live, true);
							}
						}
					});
				menu->insertAction(
					i,
					base::make_unique_q<::Ui::Menu::Action>(
						menu->menu(),
						menu->st().menu,
						std::move(repeatAct),
						&st::menuIconSend,
						&st::menuIconSend));
				break;
			}
		}
	}

	if (!(item->isRegular() || item->isEphemeral())
		|| item->isService()
		|| item->isSponsored()) {
		return;
	}

	// 3. Install Spark Plugin (top-level for .plugin / .elyx / .eaf attachments)
	if (const auto media = item->media()) {
		if (const auto doc = media->document();
			doc && Spark::Ui::IsSupportedPluginFilePath(doc->filename())) {
			menu->addAction(
				Spark::Tr(
					"Install Spark Plugin...",
					"Установить плагин Spark...",
					"Spark-Plugin installieren..."),
				[controllerWeak, itemId, doc] {
					const auto strong = controllerWeak.get();
					if (!strong || SparkSettings::streamerMode()) {
						return;
					}
					doc->saveFromDataSilent();
					const auto path = doc->filepath(true);
					if (!path.isEmpty() && QFileInfo::exists(path)) {
						Spark::Ui::InstallPluginFromLocalFile(strong, nullptr, path);
						return;
					}
					strong->showToast(Spark::Tr(
						"Downloading plugin...",
						"Загрузка плагина...",
						"Plugin wird heruntergeladen..."));
					auto waitLifetime = std::make_shared<rpl::lifetime>();
					strong->session().downloaderTaskFinished(
					) | rpl::on_next([doc, controllerWeak, waitLifetime] {
						const auto s = controllerWeak.get();
						if (!s) {
							waitLifetime->destroy();
							return;
						}
						doc->saveFromDataSilent();
						const auto ready = doc->filepath(true);
						if (!ready.isEmpty() && QFileInfo::exists(ready)) {
							waitLifetime->destroy();
							Spark::Ui::InstallPluginFromLocalFile(s, nullptr, ready);
						}
					}, *waitLifetime);
					DocumentSaveClickHandler::Save(itemId, doc);
				},
				&st::menuIconCustomize);
		}
	}

	// 3b. Message Shot (top-level for quick capture)
	if (item->isRegular()) {
		menu->addAction(
			Spark::Tr(
				"Message Shot",
				"Снимок сообщения",
				"Nachrichten-Bild"),
			[controllerWeak, itemId] {
				if (const auto strong = controllerWeak.get()) {
					if (const auto live = strong->session().data().message(itemId)) {
						ShowMessageShotBox(strong, live);
					}
				}
			},
			&st::menuIconPhoto);
	}

	// 4. Single clean "Spark Tools" submenu
	const auto accountId = static_cast<AccountId>(
		controller->session().userId().bare);
	const auto peer = item->history()->peer;
	const auto peerId = static_cast<PeerId>(peer->id.value);
	const auto msgId = static_cast<MsgId>(item->id.bare);

	auto sparkTools = std::make_unique<::Ui::PopupMenu>(
		menu,
		st::popupMenuWithIcons);

	// 4a. Bookmark Locally ★
	const auto bookmarked = PowerTools::isBookmarked(accountId, peerId, msgId);
	auto bookmarkEntry = BookmarkEntry{
		.accountId = accountId,
		.peerId = peerId,
		.msgId = msgId,
		.senderName = item->from() ? item->from()->name() : peer->name(),
		.peerName = peer->name(),
		.textPreview = !item->originalText().text.isEmpty()
			? item->originalText().text.left(240)
			: (item->media()
				? Spark::Tr("[Media]", "[Медиа]", "[Medien]")
				: QString()),
		.msgDate = item->date(),
	};
	sparkTools->addAction(
		bookmarked
			? Spark::Tr(
				"Remove Local Bookmark \u2605",
				"Удалить локальную закладку \u2605",
				"Lokales Lesezeichen entfernen \u2605")
			: Spark::Tr(
				"Bookmark Locally \u2605",
				"В локальные закладки \u2605",
				"Lokales Lesezeichen \u2605"),
		[controllerWeak, itemId, entry = std::move(bookmarkEntry)]() mutable {
			entry.createdAt = base::unixtime::now();
			const auto strong = controllerWeak.get();
			if (strong) {
				if (const auto live = strong->session().data().message(itemId)) {
					if (const auto from = live->from()) {
						entry.senderName = from->name();
					}
					if (!live->originalText().text.isEmpty()) {
						entry.textPreview = live->originalText().text.left(240);
					}
				}
			}
			const auto added = PowerTools::toggleBookmark(entry);
			if (strong) {
				strong->showToast(added
					? Spark::Tr(
						"Bookmarked locally \u2605",
						"Добавлено в локальные закладки \u2605",
						"Lokal als Lesezeichen gespeichert \u2605")
					: Spark::Tr(
						"Local bookmark removed.",
						"Локальная закладка удалена.",
						"Lokales Lesezeichen entfernt."));
			}
		},
		bookmarked ? &st::menuIconUnfave : &st::menuIconFave);

	// 4b. Add to Multi-Chat Quote Cart
	sparkTools->addAction(
		Spark::Tr(
			"Add to Quote Cart",
			"Добавить в корзину цитат",
			"In Zitat-Warenkorb legen"),
		[controllerWeak, itemId] {
			if (const auto strong = controllerWeak.get()) {
				if (const auto live = strong->session().data().message(itemId)) {
					AddMessageToQuoteCart(strong, live);
				}
			}
		},
		&st::menuIconCopy);

	// 4c. Remind Me...
	sparkTools->addAction(
		Spark::Tr("Remind Me...", "Напомнить...", "Erinnerung..."),
		[controllerWeak, itemId] {
			if (const auto strong = controllerWeak.get()) {
				if (const auto live = strong->session().data().message(itemId)) {
					ShowRemindMeBox(strong, live);
				}
			}
		},
		&st::menuIconTimer);

	// 4c. View Reply Thread Tree
	if (item->replyToId() || peer->isChat() || peer->isMegagroup() || peer->isForum()) {
		sparkTools->addAction(
			Spark::Tr(
				"View Reply Thread Tree",
				"Дерево ответов (Thread X-Ray)",
				"Antwort-Baum anzeigen"),
			[controllerWeak, itemId] {
				if (const auto strong = controllerWeak.get()) {
					if (const auto live = strong->session().data().message(itemId)) {
						ShowReplyThreadTreeBox(strong, live);
					}
				}
			},
			&st::menuIconDiscussion);
	}

	// 4d. Send via Another Account...
	if (ActiveSessionsCount() > 1) {
		sparkTools->addAction(
			Spark::Tr(
				"Send via Another Account...",
				"Отправить с другого аккаунта...",
				"Über anderes Konto senden..."),
			[controllerWeak, itemId] {
				if (const auto strong = controllerWeak.get()) {
					if (const auto live = strong->session().data().message(itemId)) {
						ShowSendViaAnotherAccountBox(strong, live);
					}
				}
			},
			&st::menuIconAddAccount);
	}

	// 4e. Code Block Diff (Pin / Diff)
	const auto codeBlocks = ExtractCodeBlocks(item);
	if (!codeBlocks.empty()) {
		const auto primaryBlock = [&]() -> CodeBlockItem {
			for (const auto &b : codeBlocks) {
				if (b.code.contains(QLatin1Char('\n'))) {
					return b;
				}
			}
			return codeBlocks.front();
		}();
		const auto currentCode = primaryBlock.code;
		const auto currentLabel = Spark::Tr(
			"Msg #%1 (%2)",
			"Сообщ. #%1 (%2)",
			"Nachr. #%1 (%2)").arg(msgId).arg(peer->name());

		sparkTools->addAction(
			Spark::Tr(
				"Pin Code for Diff",
				"Закрепить код для сравнения",
				"Code für Diff anheften"),
			[controllerWeak, currentCode, currentLabel] {
				NextGen::setPinnedDiffCodeSnippet(currentCode, currentLabel);
				ShowToastSafe(
					controllerWeak.get(),
					Spark::Tr(
						"Code block pinned for diff comparison.",
						"Блок кода закреплён для сравнения.",
						"Codeblock für Diff-Vergleich angeheftet."));
			},
			&st::menuIconPin);

		const auto pinnedCode = NextGen::pinnedDiffCodeSnippet();
		if (!pinnedCode.isEmpty()) {
			const auto pinnedLabel = NextGen::pinnedDiffCodeLabel();
			sparkTools->addAction(
				Spark::Tr(
					"Diff Code Block (vs Pinned)",
					"Сравнить код (с закреплённым)",
					"Codeblock vergleichen (mit angeheftetem)"),
				[controllerWeak, pinnedCode, pinnedLabel, currentCode, currentLabel] {
					ShowCodeBlockDiffBox(
						controllerWeak.get(),
						pinnedCode,
						pinnedLabel,
						currentCode,
						currentLabel);
				},
				&st::menuIconCustomize);
		}

		if (codeBlocks.size() >= 2) {
			const auto leftCode = codeBlocks[0].code;
			const auto rightCode = codeBlocks[1].code;
			sparkTools->addAction(
				Spark::Tr(
					"Diff Code Blocks in Message",
					"Сравнить блоки кода в сообщении",
					"Codeblöcke in Nachricht vergleichen"),
				[controllerWeak, leftCode, rightCode, msgId] {
					ShowCodeBlockDiffBox(
						controllerWeak.get(),
						leftCode,
						Spark::Tr(
							"Msg #%1 · Block 1",
							"Сообщ. #%1 · Блок 1",
							"Nachr. #%1 · Block 1").arg(msgId),
						rightCode,
						Spark::Tr(
							"Msg #%1 · Block 2",
							"Сообщ. #%1 · Блок 2",
							"Nachr. #%1 · Block 2").arg(msgId));
				},
				&st::menuIconCustomize);
		}
	}

	// 4f. Developer Inspector
	if (HasInspectorCandidate(item, selectedText)) {
		const auto inspectSource = !selectedText.trimmed().isEmpty()
			? selectedText
			: item->originalText().text;
		sparkTools->addAction(
			Spark::Tr(
				"Developer Inspector (JSON/JWT/Epoch)",
				"Инспектор разработчика (JSON/JWT/Epoch)",
				"Entwickler-Inspektor (JSON/JWT/Epoch)"),
			[controllerWeak, inspectSource] {
				ShowDeveloperInspectorBox(controllerWeak.get(), inspectSource);
			},
			&st::menuIconSearch);
	}

	// 4g. Save Media Locally / Re-send Copy Locally
	if (isProtected || HasSaveableMedia(item)) {
		sparkTools->addAction(
			Spark::Tr(
				"Save Media Locally",
				"Сохранить медиа локально",
				"Medien lokal speichern"),
			[controllerWeak, itemId] {
				if (const auto strong = controllerWeak.get()) {
					if (const auto live = strong->session().data().message(itemId)) {
						SaveOrResendProtectedItemLocally(strong, live, false);
					}
				}
			},
			&st::menuIconDownload);
	}
	if (isProtected) {
		sparkTools->addAction(
			Spark::Tr(
				"Re-send Copy Locally",
				"Отправить копию локально",
				"Kopie lokal erneut senden"),
			[controllerWeak, itemId] {
				if (const auto strong = controllerWeak.get()) {
					if (const auto live = strong->session().data().message(itemId)) {
						SaveOrResendProtectedItemLocally(strong, live, true);
					}
				}
			},
			&st::menuIconSend);
	}

	// 4h. Shadowban Sender
	if (!item->out() && item->from() && item->from() != peer) {
		const auto senderId = static_cast<PeerId>(item->from()->id.value);
		const auto senderName = item->from()->name();
		const auto banned = PowerTools::isPeerShadowbanned(accountId, senderId);
		sparkTools->addAction(
			banned
				? Spark::Tr(
					"Un-shadowban Sender",
					"Снять теневой бан",
					"Shadowban aufheben")
				: Spark::Tr(
					"Shadowban Sender",
					"Теневой бан отправителя",
					"Absender shadowbannen"),
			[controllerWeak, accountId, senderId, senderName, banned] {
				PowerTools::setPeerShadowbanned(
					accountId,
					senderId,
					!banned,
					senderName);
				if (const auto strong = controllerWeak.get()) {
					strong->showToast(!banned
						? Spark::Tr(
							"Shadowbanned %1 locally.",
							"%1 добавлен в локальный теневой бан.",
							"Lokaler Shadowban für %1 aktiviert.").arg(senderName)
						: Spark::Tr(
							"Removed shadowban for %1.",
							"Теневой бан для %1 снят.",
							"Shadowban für %1 aufgehoben.").arg(senderName));
				}
			},
			banned ? &st::menuIconUnblock : &st::menuIconBlock);
	}

	if (!sparkTools->empty()) {
		menu->addAction(
			Spark::Tr(
				"Spark Tools",
				"Инструменты Spark",
				"Spark-Werkzeuge"),
			std::move(sparkTools),
			&st::menuIconExperimental);
	}
}

} // namespace Spark::Ui

#endif // SPARK_DESKTOP_BUILD
