// Spark Desktop - Zero-login visual self-verification dump mode implementation.
#include "spark/ui/spark_visual_gallery.h"

#if defined(SPARK_DESKTOP_BUILD)

#include "spark/features/spark_unified_inbox.h"
#include "spark/theme/spark_surface_theme.h"
#include "spark/theme/spark_wallpaper_engine.h"
#include "spark/ui/spark_font_manager_box.h"
#include "spark/ui/spark_nextgen_ui.h"
#include "spark/ui/spark_quick_hud_bar.h"
#include "spark/ui/spark_settings_box.h"
#include "spark/ui/spark_theme_studio.h"
#include "spark/ui/spark_ui_helpers.h"

#include "core/application.h"
#include "settings/settings_common.h"
#include "ui/controls/emoji_button.h"
#include "ui/layers/generic_box.h"
#include "ui/painter.h"
#include "ui/rp_widget.h"
#include "ui/vertical_list.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/continuous_sliders.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/widgets/labels.h"
#include "ui/widgets/side_bar_button.h"
#include "ui/wrap/vertical_layout.h"
#include "window/main_window.h"
#include "window/window_controller.h"
#include "styles/style_chat.h"
#include "styles/style_chat_helpers.h"
#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "styles/style_settings.h"
#include "styles/style_widgets.h"
#include "styles/style_window.h"

#include <QtSvg/QSvgRenderer>

#include <QtCore/QCoreApplication>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QTimer>
#include <QtGui/QFont>
#include <QtGui/QFontMetrics>
#include <QtGui/QImage>
#include <QtGui/QLinearGradient>
#include <QtGui/QPainter>
#include <QtGui/QPainterPath>
#include <QtGui/QPixmap>
#include <QtGui/QRadialGradient>

#include <algorithm>
#include <memory>

namespace Spark::Ui {
namespace {

[[nodiscard]] QString GenerateSampleWallpaper(const QString &outDir) {
	const QString path = outDir + QStringLiteral("/_sample_wallpaper.png");
	QImage img(1280, 720, QImage::Format_ARGB32_Premultiplied);
	QPainter p(&img);
	p.setRenderHint(QPainter::Antialiasing, true);

	QLinearGradient bg(0, 0, 1280, 720);
	bg.setColorAt(0.0, QColor(0x14, 0x1A, 0x26));
	bg.setColorAt(0.55, QColor(0x1D, 0x28, 0x3D));
	bg.setColorAt(1.0, QColor(0x28, 0x21, 0x38));
	p.fillRect(img.rect(), bg);

	QRadialGradient orb1(340, 220, 320);
	orb1.setColorAt(0.0, QColor(0x58, 0x65, 0xF2, 95));
	orb1.setColorAt(1.0, QColor(0x58, 0x65, 0xF2, 0));
	p.fillRect(img.rect(), orb1);

	QRadialGradient orb2(940, 500, 360);
	orb2.setColorAt(0.0, QColor(0x3B, 0x82, 0xF6, 85));
	orb2.setColorAt(1.0, QColor(0x3B, 0x82, 0xF6, 0));
	p.fillRect(img.rect(), orb2);

	p.setPen(QPen(QColor(255, 255, 255, 22), 1.5));
	for (int i = 0; i < 6; ++i) {
		p.drawEllipse(QPointF(680 + i * 36, 360 - i * 18), 110 + i * 38, 110 + i * 38);
	}
	p.end();
	img.save(path, "PNG");
	return path;
}

class SurfaceGalleryWidget final : public ::Ui::RpWidget {
public:
	explicit SurfaceGalleryWidget(Spark::ComposerStyle styleMode)
	: ::Ui::RpWidget(nullptr)
	, _styleMode(styleMode) {
		setAttribute(Qt::WA_DontShowOnScreen, false);
		setFixedSize(1180, 720);

		// Real Spark::Ui::QuickHudBar in session-free preview mode at bottom of sidebar!
		_hud = new QuickHudBar(this, nullptr);
		_hud->setPreviewCounts(true, 4, 2, 12);
		_hud->setGeometry(68, height() - 34, 280, 34);
		_hud->show();

		// Real Ui::EmojiButton embedded inside composer to prove transparent background!
		_emojiBtn = new ::Ui::EmojiButton(this, st::historyAttachEmoji);
		const int composerH = 52;
		const int insetX = (_styleMode == ComposerStyle::FloatingPill) ? 10 : 0;
		const int composerTop = height() - composerH;
		_emojiBtn->move(
			width() - insetX - 52 - _emojiBtn->width(),
			composerTop + (composerH - _emojiBtn->height()) / 2);
		_emojiBtn->show();
	}

protected:
	void paintEvent(QPaintEvent *) override {
		QPainter p(this);
		PainterHighQualityEnabler hq(p);

		constexpr int kRailW = 68;
		constexpr int kSidebarW = 280;
		constexpr int kChatX = kRailW + kSidebarW;
		const int chatW = width() - kChatX;
		constexpr int kHeaderH = 54;
		constexpr int kPinnedH = 44;
		constexpr int kComposerH = 54;

		// 1. Folder Rail (FolderRailBg + FolderRail glass)
		const QRect railRect(0, 0, kRailW, height());
		if (!Spark::ThemeStudio::paintBehindWidget(
				p,
				this,
				railRect,
				SurfaceTheme::resolvedRoleColor(UiElementColorRole::FolderRailBg),
				true,
				ThemeSurfaceKind::FolderRail)) {
			p.fillRect(railRect, SurfaceTheme::resolvedRoleColor(UiElementColorRole::FolderRailBg));
		}
		// Draw clean monochrome icons in folder rail
		const style::icon *railIcons[] = {
			&st::menuIconChats,
			&st::menuIconGroups,
			&st::menuIconChannel,
			&st::menuIconSettings,
		};
		for (int i = 0; i < 4; ++i) {
			const QRect itemR(12, 18 + i * 56, 44, 44);
			if (i == 0) {
				p.setPen(Qt::NoPen);
				p.setBrush(SurfaceTheme::resolvedRoleColor(UiElementColorRole::AccentColor));
				p.drawRoundedRect(itemR, 12, 12);
			}
			const auto ic = railIcons[i];
			const int ix = itemR.left() + (itemR.width() - ic->width()) / 2;
			const int iy = itemR.top() + (itemR.height() - ic->height()) / 2;
			ic->paint(p, ix, iy, width(), (i == 0) ? QColor(255, 255, 255) : SurfaceTheme::resolvedRoleColor(UiElementColorRole::SecondaryTextFg));
		}

		// 2. Sidebar (SidebarBg + Sidebar glass)
		const QRect sideRect(kRailW, 0, kSidebarW, height() - 34);
		if (!Spark::ThemeStudio::paintBehindWidget(
				p,
				this,
				sideRect,
				SurfaceTheme::resolvedRoleColor(UiElementColorRole::SidebarBg),
				true,
				ThemeSurfaceKind::Sidebar)) {
			p.fillRect(sideRect, SurfaceTheme::resolvedRoleColor(UiElementColorRole::SidebarBg));
		}
		// Search pill
		const QRect searchPill(kRailW + 12, 11, kSidebarW - 24, 32);
		p.setPen(Qt::NoPen);
		p.setBrush(SurfaceTheme::resolvedRoleColor(UiElementColorRole::MutedSurfaceBg));
		p.drawRoundedRect(searchPill, 16, 16);
		p.setPen(SurfaceTheme::resolvedRoleColor(UiElementColorRole::SecondaryTextFg));
		QFont uiFont = font();
		uiFont.setPointSizeF(9.2);
		p.setFont(uiFont);
		p.drawText(searchPill.adjusted(14, 0, -14, 0), Qt::AlignVCenter | Qt::AlignLeft, QStringLiteral("Поиск / Search"));

		// Sample chat list rows
		struct SideRow { const char *name; const char *msg; const char *time; bool active; int badge; };
		const SideRow sideRows[] = {
			{ "Spark Design Lab", "Обновили композер и иконки HUD", "15:14", true, 0 },
			{ "Алексей (Dev)", "Проверь шрифт Source Sans 3", "14:52", false, 3 },
			{ "AI Local Models", "Qwen3-4B Q4_K_M готов к запуску", "13:18", false, 12 },
			{ "Сохраненные", "Заметки по релизу Spark 3.1", "Вчера", false, 0 },
		};
		for (int i = 0; i < 4; ++i) {
			const QRect rowR(kRailW + 6, 56 + i * 62, kSidebarW - 12, 56);
			if (sideRows[i].active) {
				p.setPen(Qt::NoPen);
				p.setBrush(SurfaceTheme::resolvedRoleColor(UiElementColorRole::SidebarActiveBg));
				p.drawRoundedRect(rowR, 10, 10);
			}
			p.setPen(Qt::NoPen);
			p.setBrush(UnifiedInbox::deterministicAccountColor(100 + i));
			p.drawEllipse(rowR.left() + 8, rowR.top() + 9, 38, 38);

			QFont boldF = uiFont;
			boldF.setWeight(QFont::DemiBold);
			p.setFont(boldF);
			p.setPen(sideRows[i].active ? QColor(255, 255, 255) : SurfaceTheme::resolvedRoleColor(UiElementColorRole::PrimaryTextFg));
			p.drawText(QRect(rowR.left() + 56, rowR.top() + 8, rowR.width() - 108, 20), Qt::AlignLeft | Qt::AlignVCenter, QString::fromUtf8(sideRows[i].name));

			p.setFont(uiFont);
			p.setPen(sideRows[i].active ? QColor(235, 240, 255) : SurfaceTheme::resolvedRoleColor(UiElementColorRole::SecondaryTextFg));
			p.drawText(QRect(rowR.left() + 56, rowR.top() + 29, rowR.width() - 96, 18), Qt::AlignLeft | Qt::AlignVCenter, QString::fromUtf8(sideRows[i].msg));

			if (sideRows[i].badge > 0) {
				const QRect br(rowR.right() - 34, rowR.top() + 28, 26, 18);
				p.setPen(Qt::NoPen);
				p.setBrush(SurfaceTheme::resolvedRoleColor(UiElementColorRole::AccentColor));
				p.drawRoundedRect(br, 9, 9);
				p.setPen(QColor(255, 255, 255));
				p.drawText(br, Qt::AlignCenter, QString::number(sideRows[i].badge));
			}
		}

		// 3. Chat pane background (Wallpaper + Chat glass)
		const QRect chatRect(kChatX, 0, chatW, height());
		if (!Spark::ThemeStudio::paintBehindWidget(
				p,
				this,
				chatRect,
				SurfaceTheme::resolvedRoleColor(UiElementColorRole::SidebarBg),
				true,
				ThemeSurfaceKind::Chat)) {
			p.fillRect(chatRect, SurfaceTheme::resolvedRoleColor(UiElementColorRole::SidebarBg));
		}

		// 4. Header + PinnedBar (Header glass)
		const QRect hdrRect(kChatX, 0, chatW, kHeaderH);
		Spark::ThemeStudio::paintBehindWidget(
			p,
			this,
			hdrRect,
			SurfaceTheme::resolvedRoleColor(UiElementColorRole::HeaderBg),
			true,
			ThemeSurfaceKind::Header);
		QFont hdrFont = uiFont;
		hdrFont.setPointSizeF(10.5);
		hdrFont.setWeight(QFont::DemiBold);
		p.setFont(hdrFont);
		p.setPen(SurfaceTheme::resolvedRoleColor(UiElementColorRole::PrimaryTextFg));
		p.drawText(QRect(kChatX + 18, 8, 360, 22), Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("Spark Design Lab"));
		p.setFont(uiFont);
		p.setPen(SurfaceTheme::resolvedRoleColor(UiElementColorRole::SecondaryTextFg));
		p.drawText(QRect(kChatX + 18, 29, 360, 18), Qt::AlignLeft | Qt::AlignVCenter,
			_styleMode == ComposerStyle::FloatingPill
				? QStringLiteral("Layered Glass · Floating Pill Composer")
				: QStringLiteral("Layered Glass · Docked Bar Composer"));

		const QRect pinRect(kChatX, kHeaderH, chatW, kPinnedH);
		Spark::ThemeStudio::paintBehindWidget(
			p,
			this,
			pinRect,
			SurfaceTheme::resolvedRoleColor(UiElementColorRole::HeaderBg),
			true,
			ThemeSurfaceKind::Header);
		p.fillRect(kChatX, kHeaderH, chatW, 1, QColor(255, 255, 255, 24));
		p.fillRect(kChatX + 16, kHeaderH + 9, 3, 26, SurfaceTheme::resolvedRoleColor(UiElementColorRole::AccentColor));
		p.setPen(SurfaceTheme::resolvedRoleColor(UiElementColorRole::AccentColor));
		p.setFont(hdrFont);
		p.drawText(QRect(kChatX + 26, kHeaderH + 6, 300, 18), Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("Pinned message"));
		p.setPen(SurfaceTheme::resolvedRoleColor(UiElementColorRole::SecondaryTextFg));
		p.setFont(uiFont);
		p.drawText(QRect(kChatX + 26, kHeaderH + 23, 460, 16), Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("Zero-crash FFmpeg wallpaper engine + monochrome vector HUD"));

		// 5. Unread divider pill (MutedSurfaceBg translucent)
		const QRect unreadPill(kChatX + 16, kHeaderH + kPinnedH + 14, chatW - 32, 26);
		QColor muted = SurfaceTheme::resolvedRoleColor(UiElementColorRole::MutedSurfaceBg);
		muted.setAlpha(196);
		p.setBrush(muted);
		p.setPen(QPen(QColor(255, 255, 255, 42), 1.0));
		p.drawRoundedRect(unreadPill, 10, 10);
		p.setPen(SurfaceTheme::resolvedRoleColor(UiElementColorRole::PrimaryTextFg));
		p.drawText(unreadPill, Qt::AlignCenter, QStringLiteral("Unread messages · Непрочитанные сообщения"));

		// 6. Incoming & Outgoing message bubbles + monospace code sample
		const auto drawBubble = [&](const QRect &br, const QColor &bg, const QString &text, const QString &codeLine) {
			p.setPen(Qt::NoPen);
			p.setBrush(bg);
			p.drawRoundedRect(br, 14, 14);
			p.setFont(uiFont);
			p.setPen(SurfaceTheme::resolvedRoleColor(UiElementColorRole::PrimaryTextFg));
			p.drawText(br.adjusted(14, 10, -14, -10), Qt::TextWordWrap, text);
			if (!codeLine.isEmpty()) {
				const QRect codeR(br.left() + 12, br.bottom() - 34, br.width() - 24, 24);
				p.setBrush(QColor(0, 0, 0, 75));
				p.drawRoundedRect(codeR, 6, 6);
				QFont mono(QStringLiteral("Consolas"));
				mono.setPointSizeF(8.8);
				p.setFont(mono);
				p.setPen(QColor(0xA6, 0xE3, 0xA1));
				p.drawText(codeR.adjusted(8, 0, -8, 0), Qt::AlignVCenter | Qt::AlignLeft, codeLine);
			}
		};
		drawBubble(
			QRect(kChatX + 20, 152, 430, 86),
			SurfaceTheme::resolvedRoleColor(UiElementColorRole::IncomingBubbleBg),
			QStringLiteral("Привет! Проверь прозрачность всех панелей, кнопку эмодзи и скругление чат-бара."),
			QStringLiteral("const auto ok = WallpaperEngine::validate(path);"));
		drawBubble(
			QRect(width() - 410, 256, 386, 62),
			SurfaceTheme::resolvedRoleColor(UiElementColorRole::OutgoingBubbleBg),
			QStringLiteral("Всё ровно: никаких эмодзи в HUD, GIF декодируется в FFmpeg, а PopupMenu остаётся плотным и читаемым."),
			QString());

		// 7. Elevated PopupMenu preview (solid ElevatedSurfaceBg >= 85% opacity — zero wallpaper bleed!)
		const QRect menuRect(width() - 248, 344, 224, 186);
		QColor elev = SurfaceTheme::resolvedRoleColor(UiElementColorRole::ElevatedSurfaceBg);
		elev.setAlpha(242);
		p.setPen(QPen(QColor(255, 255, 255, 36), 1.0));
		p.setBrush(elev);
		p.drawRoundedRect(menuRect, 10, 10);
		const char *menuLabels[] = {
			"Mute notifications",
			"View profile",
			"Set Wallpaper",
			"Spark Tools   >",
			"Clear history",
		};
		for (int i = 0; i < 5; ++i) {
			const QRect mr(menuRect.left() + 8, menuRect.top() + 8 + i * 34, menuRect.width() - 16, 30);
			if (i == 3) {
				p.setPen(Qt::NoPen);
				p.setBrush(SurfaceTheme::resolvedRoleColor(UiElementColorRole::MutedSurfaceBg));
				p.drawRoundedRect(mr, 6, 6);
			}
			p.setFont(uiFont);
			p.setPen(SurfaceTheme::resolvedRoleColor(UiElementColorRole::PrimaryTextFg));
			p.drawText(mr.adjusted(12, 0, -12, 0), Qt::AlignVCenter | Qt::AlignLeft, QString::fromUtf8(menuLabels[i]));
		}

		// 8. Composer area (FloatingPill OR DockedBar — matching HistoryWidget::drawField!)
		const QRect compFull(kChatX, height() - kComposerH, chatW, kComposerH);
		if (_styleMode == ComposerStyle::FloatingPill) {
			const QRect pillRect = compFull.adjusted(10, 4, -10, -6);
			QPainterPath path;
			path.addRoundedRect(QRectF(pillRect), 12.0, 12.0);
			p.save();
			p.setClipPath(path, Qt::IntersectClip);
			if (!Spark::ThemeStudio::paintBehindWidget(
					p,
					this,
					pillRect,
					SurfaceTheme::resolvedRoleColor(UiElementColorRole::ComposerBg),
					true,
					ThemeSurfaceKind::Composer)) {
				p.fillPath(path, SurfaceTheme::resolvedRoleColor(UiElementColorRole::ComposerBg));
			}
			p.restore();
			p.setPen(QPen(QColor(255, 255, 255, 48), 1.0));
			p.setBrush(Qt::NoBrush);
			p.drawRoundedRect(QRectF(pillRect).adjusted(0.5, 0.5, -0.5, -0.5), 12.0, 12.0);
		} else {
			if (!Spark::ThemeStudio::paintBehindWidget(
					p,
					this,
					compFull,
					SurfaceTheme::resolvedRoleColor(UiElementColorRole::ComposerBg),
					true,
					ThemeSurfaceKind::Composer)) {
				p.fillRect(compFull, SurfaceTheme::resolvedRoleColor(UiElementColorRole::ComposerBg));
			}
			p.fillRect(compFull.left(), compFull.top(), compFull.width(), 1, QColor(255, 255, 255, 28));
		}
		// Composer placeholder & attach/send icons (real Ui::EmojiButton paints right beside send!)
		const int cInset = (_styleMode == ComposerStyle::FloatingPill) ? 18 : 10;
		st::menuIconFile.paint(p, compFull.left() + cInset, compFull.top() + 14, width(), SurfaceTheme::resolvedRoleColor(UiElementColorRole::SecondaryTextFg));
		p.setFont(uiFont);
		p.setPen(SurfaceTheme::resolvedRoleColor(UiElementColorRole::SecondaryTextFg));
		p.drawText(QRect(compFull.left() + cInset + 36, compFull.top(), 320, kComposerH), Qt::AlignVCenter | Qt::AlignLeft, QStringLiteral("Write a message..."));
		st::menuIconSend.paint(p, compFull.right() - cInset - 26, compFull.top() + 14, width(), SurfaceTheme::resolvedRoleColor(UiElementColorRole::AccentColor));
	}

private:
	Spark::ComposerStyle _styleMode = ComposerStyle::FloatingPill;
	QuickHudBar *_hud = nullptr;
	::Ui::EmojiButton *_emojiBtn = nullptr;
};

class UnifiedInboxPreviewWidget final : public ::Ui::RpWidget {
public:
	UnifiedInboxPreviewWidget()
	: ::Ui::RpWidget(nullptr)
	, _snapshot(UnifiedInbox::buildPreviewSnapshot()) {
		setFixedSize(560, 440);
	}

protected:
	void paintEvent(QPaintEvent *) override {
		QPainter p(this);
		PainterHighQualityEnabler hq(p);
		p.fillRect(rect(), SurfaceTheme::resolvedRoleColor(UiElementColorRole::ElevatedSurfaceBg));

		QFont titleF = font();
		titleF.setPointSizeF(12.0);
		titleF.setWeight(QFont::DemiBold);
		p.setFont(titleF);
		p.setPen(SurfaceTheme::resolvedRoleColor(UiElementColorRole::PrimaryTextFg));
		p.drawText(QRect(20, 16, width() - 40, 26), Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("Unified Multi-Account Inbox"));

		QFont chipF = font();
		chipF.setPointSizeF(8.2);
		chipF.setWeight(QFont::DemiBold);
		int chipX = 20;
		for (int i = 0; i < _snapshot.accounts.size(); ++i) {
			const auto &acc = _snapshot.accounts[i];
			const QString label = QStringLiteral("%1 (%2)").arg(acc.shortTag).arg(acc.unreadChats);
			const int w = QFontMetrics(chipF).horizontalAdvance(label) + 18;
			const QRect cr(chipX, 50, w, 24);
			QColor bg = acc.chipColor;
			bg.setAlpha(48);
			p.setBrush(bg);
			p.setPen(QPen(acc.chipColor, 1.0));
			p.drawRoundedRect(cr, 12, 12);
			p.setFont(chipF);
			p.setPen(SurfaceTheme::resolvedRoleColor(UiElementColorRole::PrimaryTextFg));
			p.drawText(cr, Qt::AlignCenter, label);
			chipX += w + 8;
		}

		QFont rowTitleF = font();
		rowTitleF.setPointSizeF(9.6);
		rowTitleF.setWeight(QFont::DemiBold);
		QFont bodyF = font();
		bodyF.setPointSizeF(8.8);

		for (int i = 0; i < _snapshot.entries.size(); ++i) {
			const auto &e = _snapshot.entries[i];
			const QRect card(18, 90 + i * 70, width() - 36, 62);
			p.setBrush(SurfaceTheme::resolvedRoleColor(UiElementColorRole::SidebarBg));
			QColor border = e.unreadMentions > 0
				? SurfaceTheme::resolvedRoleColor(UiElementColorRole::AccentColor)
				: QColor(255, 255, 255, 36);
			p.setPen(QPen(border, 1.0));
			p.drawRoundedRect(card, 10, 10);

			p.setPen(Qt::NoPen);
			p.setBrush(e.accountChipColor);
			p.drawRoundedRect(QRectF(card.left() + 3, card.top() + 10, 3, card.height() - 20), 1.5, 1.5);

			const QRect av(card.left() + 14, card.top() + 12, 38, 38);
			QColor avBg = e.accountChipColor;
			avBg.setAlpha(55);
			p.setBrush(avBg);
			p.setPen(QPen(e.accountChipColor, 1.0));
			p.drawEllipse(av);
			p.setFont(rowTitleF);
			p.setPen(SurfaceTheme::resolvedRoleColor(UiElementColorRole::PrimaryTextFg));
			p.drawText(av, Qt::AlignCenter, e.peerInitials);

			const int tx = av.right() + 12;
			p.drawText(QRect(tx, card.top() + 9, 220, 20), Qt::AlignLeft | Qt::AlignVCenter, e.peerTitle);

			const int tw = QFontMetrics(rowTitleF).horizontalAdvance(e.peerTitle);
			const int cw = QFontMetrics(chipF).horizontalAdvance(e.accountShortTag) + 12;
			const QRect ac(tx + tw + 8, card.top() + 11, cw, 17);
			QColor acBg = e.accountChipColor;
			acBg.setAlpha(48);
			p.setBrush(acBg);
			p.setPen(QPen(e.accountChipColor, 1.0));
			p.drawRoundedRect(ac, 8, 8);
			p.setFont(chipF);
			p.setPen(SurfaceTheme::resolvedRoleColor(UiElementColorRole::PrimaryTextFg));
			p.drawText(ac, Qt::AlignCenter, e.accountShortTag);

			p.setPen(SurfaceTheme::resolvedRoleColor(UiElementColorRole::SecondaryTextFg));
			p.drawText(QRect(card.right() - 70, card.top() + 9, 58, 20), Qt::AlignRight | Qt::AlignVCenter, e.timeText);

			p.setFont(bodyF);
			p.drawText(QRect(tx, card.top() + 33, card.width() - (tx - card.left()) - 86, 20), Qt::AlignLeft | Qt::AlignVCenter,
				QFontMetrics(bodyF).elidedText(e.previewText, Qt::ElideRight, card.width() - (tx - card.left()) - 86));

			int rx = card.right() - 12;
			if (e.unreadCount > 0) {
				const QString b = QString::number(e.unreadCount);
				const int bw = std::max(24, QFontMetrics(chipF).horizontalAdvance(b) + 12);
				const QRect br(rx - bw, card.top() + 34, bw, 18);
				p.setPen(Qt::NoPen);
				p.setBrush(e.muted ? SurfaceTheme::resolvedRoleColor(UiElementColorRole::MutedSurfaceBg) : SurfaceTheme::resolvedRoleColor(UiElementColorRole::AccentColor));
				p.drawRoundedRect(br, 9, 9);
				p.setFont(chipF);
				p.setPen(QColor(255, 255, 255));
				p.drawText(br, Qt::AlignCenter, b);
				rx -= (bw + 6);
			}
			if (e.unreadMentions > 0) {
				const QString m = u"@%1"_q.arg(e.unreadMentions);
				const int mw = QFontMetrics(chipF).horizontalAdvance(m) + 12;
				const QRect mr(rx - mw, card.top() + 34, mw, 18);
				p.setPen(Qt::NoPen);
				p.setBrush(QColor(0x58, 0x65, 0xF2));
				p.drawRoundedRect(mr, 9, 9);
				p.setFont(chipF);
				p.setPen(QColor(255, 255, 255));
				p.drawText(mr, Qt::AlignCenter, m);
			}
		}
	}

private:
	UnifiedInbox::Snapshot _snapshot;
};

class FolderRailAndBrandAuditWidget final : public ::Ui::RpWidget {
public:
	FolderRailAndBrandAuditWidget()
	: ::Ui::RpWidget(nullptr) {
		setFixedSize(980, 520);

		const auto makeRailBtn = [&](const QString &label, const style::icon &ic, int y, bool active) {
			auto *btn = new ::Ui::SideBarButton(
				this,
				TextWithEntities{ label },
				st::windowFiltersButton);
			btn->setIconOverride(&ic, &ic);
			btn->setActive(active);
			btn->setProperty("sparkGlassRail", true);
			btn->setAttribute(Qt::WA_OpaquePaintEvent, false);
			btn->setGeometry(0, y, st::windowFiltersWidth, 62);
			btn->show();
			return btn;
		};
		auto *allBtn = makeRailBtn(QStringLiteral("All chats"), st::menuIconChats, 64, true);
		allBtn->setBadge(QStringLiteral("465"), false);
		auto *f1 = makeRailBtn(QStringLiteral("Dev"), st::menuIconGroups, 128, false);
		f1->setBadge(QStringLiteral("4"), false);
		auto *f2 = makeRailBtn(QStringLiteral("Channels"), st::menuIconChannel, 192, false);
		f2->setBadge(QStringLiteral("14"), true);
		makeRailBtn(QStringLiteral("Edit"), st::menuIconCustomize, 256, false);

		// Real SettingsButton with unified AddSparkStarIcon
		const auto sparkRow = ::Settings::AddButtonWithIcon(
			new ::Ui::VerticalLayout(this),
			rpl::single(QStringLiteral("Spark Settings (Unified Mark)")),
			st::mainMenuButton,
			{});
		AddSparkStarIcon(sparkRow, true);
		sparkRow->parentWidget()->setGeometry(340, 290, 320, 48);
		sparkRow->parentWidget()->show();
	}

protected:
	void paintEvent(QPaintEvent *) override {
		QPainter p(this);
		PainterHighQualityEnabler hq(p);

		// Full wallpaper behind the left real Folder Rail + Docked Full Sidebar demo
		const QRect railRect(0, 0, st::windowFiltersWidth, height());
		if (!Spark::ThemeStudio::paintBehindWidget(
				p,
				this,
				railRect,
				st::windowFiltersButton.textBg->c,
				true,
				ThemeSurfaceKind::FolderRail)) {
			p.fillRect(railRect, st::windowFiltersButton.textBg);
		}
		// Top hamburger icon inside transparent rail
		st::menuIconManage.paint(
			p,
			(st::windowFiltersWidth - st::menuIconManage.width()) / 2,
			20,
			width(),
			st::sideBarIconFg->c);

		// Docked Full Sidebar Column beside Folder Rail (zero overlap!)
		const int dockX = st::windowFiltersWidth;
		const int dockW = 244;
		const QRect dockRect(dockX, 0, dockW, height());
		p.fillRect(dockRect, st::mainMenuBg);
		p.fillRect(dockX + dockW, 0, 1, height(), st::shadowFg);
		QFont titleF = font();
		titleF.setPointSizeF(10.5);
		titleF.setWeight(QFont::DemiBold);
		p.setFont(titleF);
		p.setPen(st::windowBoldFg);
		p.drawText(QRect(dockX + 18, 22, dockW - 36, 24), Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("Docked Full Sidebar"));
		QFont subF = font();
		subF.setPointSizeF(9.0);
		p.setFont(subF);
		p.setPen(st::windowSubTextFg);
		p.drawText(QRect(dockX + 18, 48, dockW - 36, 20), Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("Uniform mainMenuBg == windowBg"));

		const char *rows[] = { "My Profile", "New Group", "Saved Messages", "Spark Settings", "Mention Radar", "All Accounts Inbox", "Settings", "Ghost Mode", "Night Mode" };
		for (int i = 0; i < 9; ++i) {
			const QRect rr(dockX, 84 + i * 38, dockW, 38);
			p.fillRect(rr, (i == 3) ? st::windowBgOver : st::windowBg);
			p.setPen(st::windowFg);
			p.drawText(rr.adjusted(20, 0, -16, 0), Qt::AlignVCenter | Qt::AlignLeft, QString::fromUtf8(rows[i]));
		}
		p.setPen(st::windowSubTextFg);
		p.drawText(QRect(dockX + 18, height() - 42, dockW - 36, 24), Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("Spark 7.4.1 · Full Mode"));

		// Right pane: Unified Brand Mark showcase (Window/Taskbar/Tray + Monochrome Tray SVG)
		const QRect rightPane(dockX + dockW + 1, 0, width() - (dockX + dockW + 1), height());
		p.fillRect(rightPane, st::boxBg);

		p.setFont(titleF);
		p.setPen(st::windowBoldFg);
		p.drawText(QRect(340, 24, 600, 26), Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("Unified Spark Brand Icons (Taskbar, Tray, ICO & Settings)"));
		p.setFont(subF);
		p.setPen(st::windowSubTextFg);
		p.drawText(QRect(340, 52, 600, 20), Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("Single orbital-star mark on obsidian squircle + matching monochrome tray SVG"));

		const QIcon appIcon = Window::CreateIcon(nullptr, false);
		const int sizes[] = { 16, 24, 32, 48, 96 };
		int x = 340;
		for (int sz : sizes) {
			const QPixmap pm = appIcon.pixmap(sz, sz);
			p.drawPixmap(x, 100 + (96 - sz) / 2, pm);
			p.setPen(st::windowSubTextFg);
			p.drawText(QRect(x - 6, 206, sz + 12, 18), Qt::AlignCenter, QString::number(sz));
			x += sz + 24;
		}

		// Render monochrome tray SVG (dark & light taskbar variants)
		QFile svgFile(u":/gui/icons/tray/monochrome.svg"_q);
		if (svgFile.open(QIODevice::ReadOnly)) {
			const QByteArray svgData = svgFile.readAll();
			QSvgRenderer renderer(svgData);
			const QRect darkTray(760, 118, 56, 56);
			p.setBrush(QColor(18, 20, 24));
			p.setPen(QPen(QColor(255, 255, 255, 36), 1.0));
			p.drawRoundedRect(darkTray, 10, 10);
			renderer.render(&p, QRectF(darkTray.adjusted(14, 14, -14, -14)));
			p.setPen(st::windowSubTextFg);
			p.drawText(QRect(746, 182, 84, 36), Qt::AlignCenter, QStringLiteral("Tray SVG\n(Dark)"));
		}

		// FloatingPill + Active Reply Bar + Raised AI Tooltip geometry preview
		const QRect compStage(340, 356, 610, 146);
		if (!Spark::ThemeStudio::paintBehindWidget(
				p,
				this,
				compStage,
				st::windowBg->c,
				true,
				ThemeSurfaceKind::Chat)) {
			p.fillRect(compStage, st::windowBg);
		}
		// Pill with Reply bar + 4px top pad + 6px bottom float gap + hairline separator
		const QRect pillR(compStage.left() + 10, compStage.bottom() - 98, compStage.width() - 20, 92);
		QPainterPath pillPath;
		pillPath.addRoundedRect(QRectF(pillR), 14.0, 14.0);
		p.save();
		p.setClipPath(pillPath, Qt::IntersectClip);
		if (!Spark::ThemeStudio::paintBehindWidget(
				p,
				this,
				pillR,
				st::historyReplyBg->c,
				true,
				ThemeSurfaceKind::Composer)) {
			p.fillPath(pillPath, st::historyReplyBg);
		}
		p.restore();
		p.setPen(QPen(QColor(255, 255, 255, 52), 1.0));
		p.setBrush(Qt::NoBrush);
		p.drawRoundedRect(QRectF(pillR).adjusted(0.5, 0.5, -0.5, -0.5), 14.0, 14.0);

		// Hairline divider between reply row and field row
		const int divY = pillR.top() + 46;
		p.fillRect(pillR.left() + 12, divY, pillR.width() - 24, 1, QColor(255, 255, 255, 36));
		// Reply header properly inset inside pill (zero clipping!)
		p.setPen(st::windowActiveTextFg);
		p.setFont(titleF);
		p.drawText(QRect(pillR.left() + 42, pillR.top() + 6, 360, 18), Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("Reply to Kirill"));
		p.setPen(st::windowFg);
		p.setFont(subF);
		p.drawText(QRect(pillR.left() + 42, pillR.top() + 24, 420, 18), Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("https://youtu.be/example-preview-url"));
		// Cancel X properly inset inside right pill edge
		p.setPen(st::windowSubTextFg);
		p.drawText(QRect(pillR.right() - 32, pillR.top() + 10, 22, 24), Qt::AlignCenter, QStringLiteral("×"));
		// Composer input row
		p.setPen(st::windowFg);
		p.drawText(QRect(pillR.left() + 42, divY + 12, 340, 22), Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("Write a message..."));

		// Raised AI tooltip positioned ABOVE pillR (zero overlap with reply bar, zero clipping!)
		const QRect tipR(pillR.right() - 266, pillR.top() - 44, 246, 36);
		p.setBrush(QColor(15, 18, 24, 244));
		p.setPen(QPen(QColor(255, 255, 255, 42), 1.0));
		p.drawRoundedRect(tipR, 8, 8);
		p.setPen(QColor(242, 244, 248));
		p.drawText(tipR.adjusted(10, 0, -10, 0), Qt::AlignVCenter | Qt::AlignLeft, QStringLiteral("Rewrite or translate using AI."));
	}
};

} // namespace

QString VisualDumpDirFromArgs() {
	const auto envDir = qEnvironmentVariable("SPARK_VISUAL_DUMP_DIR").trimmed();
	if (!envDir.isEmpty()) {
		return envDir;
	}
	const auto args = QCoreApplication::arguments();
	for (int i = 1; i < args.size(); ++i) {
		if (args[i] == QStringLiteral("--spark-visual-dump") && (i + 1) < args.size()) {
			return args[i + 1].trimmed();
		}
		if (args[i].startsWith(QStringLiteral("--spark-visual-dump="))) {
			return args[i].mid(20).trimmed();
		}
	}
	return {};
}

void ScheduleVisualDumpMode(const QString &outputDir) {
	if (outputDir.isEmpty()) {
		return;
	}
	QTimer::singleShot(600, [outputDir] {
		QDir().mkpath(outputDir);
		WallpaperEngine::ensureInitialized();

		QJsonObject report;
		QJsonArray captures;

		// 0. Check whether startup crash-sentinel rollback fired cleanly
		const QString rollbackNotice = WallpaperEngine::takeStartupRollbackNotice();
		report.insert(QStringLiteral("startup_rollback_notice"), rollbackNotice);

		// 1. Corrupt GIF rejection test (must reject cleanly without crashing!)
		const QString badGifPath = outputDir + QStringLiteral("/_corrupt_test.gif");
		{
			QFile f(badGifPath);
			if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
				f.write("GIF89a\x10\x00\x10\x00\xF7\x00\x00CORRUPTED_GARBAGE_DATA");
				f.close();
			}
		}
		const auto badGifCheck = WallpaperEngine::validateCandidate(badGifPath);
		report.insert(QStringLiteral("corrupt_gif_rejected"), !badGifCheck.ok);
		report.insert(QStringLiteral("corrupt_gif_error"), badGifCheck.message);

		// 2. Apply Discord Frost restrained palette + generated sample wallpaper
		const auto sampleWp = GenerateSampleWallpaper(outputDir);
		QString wpErr;
		const bool wpLoaded = WallpaperEngine::setPathValidated(sampleWp, true, &wpErr, true);
		report.insert(QStringLiteral("sample_wallpaper_loaded"), wpLoaded);
		report.insert(QStringLiteral("sample_wallpaper_error"), wpErr);

		std::array<std::optional<QColor>, SurfaceTheme::kRoleCount> discordFrost = {
			QColor(0x2B, 0x2D, 0x31), // SidebarBg
			QColor(0x40, 0x42, 0x49), // SidebarActiveBg
			QColor(0x31, 0x33, 0x38), // HeaderBg
			QColor(0x38, 0x3A, 0x40), // ComposerBg
			QColor(0x2B, 0x2D, 0x31), // IncomingBubbleBg
			QColor(0x3F, 0x4A, 0x8A), // OutgoingBubbleBg
			QColor(0x58, 0x65, 0xF2), // AccentColor
			QColor(0xF2, 0xF3, 0xF5), // PrimaryTextFg
			QColor(0x1E, 0x1F, 0x22), // FolderRailBg
			QColor(0x23, 0x24, 0x28), // ElevatedSurfaceBg
			QColor(0x38, 0x3A, 0x40), // MutedSurfaceBg
			QColor(0xB5, 0xBA, 0xC1), // SecondaryTextFg
		};
		SurfaceTheme::applyPaletteBatch(discordFrost, true);
		SurfaceTheme::setFolderRailGlassOpacityPercent(84);
		SurfaceTheme::setSidebarGlassOpacityPercent(78);
		SurfaceTheme::setHeaderGlassOpacityPercent(78);
		SurfaceTheme::setChatGlassOpacityPercent(52);
		SurfaceTheme::setComposerGlassOpacityPercent(84);

		const auto contrast = SurfaceTheme::contrastRatio(
			SurfaceTheme::resolvedRoleColor(UiElementColorRole::PrimaryTextFg),
			SurfaceTheme::resolvedRoleColor(UiElementColorRole::SidebarBg));
		report.insert(QStringLiteral("discord_frost_contrast_ratio"), contrast);
		report.insert(QStringLiteral("readability_warning_active"), SurfaceTheme::checkReadabilityWarning().has_value());

		const auto recordCapture = [&](const QString &name, const QPixmap &pm) {
			const QString outPath = outputDir + QLatin1Char('/') + name;
			const bool saved = !pm.isNull() && pm.save(outPath, "PNG");
			QJsonObject item;
			item.insert(QStringLiteral("file"), name);
			item.insert(QStringLiteral("ok"), saved);
			item.insert(QStringLiteral("width"), pm.width());
			item.insert(QStringLiteral("height"), pm.height());
			captures.append(item);
		};

		// 3. Layer B: Session-free Surface Gallery (FloatingPill + DockedBar + UnifiedInbox)
		SurfaceTheme::setComposerStyle(ComposerStyle::FloatingPill);
		{
			SurfaceGalleryWidget gallery(ComposerStyle::FloatingPill);
			gallery.ensurePolished();
			recordCapture(QStringLiteral("04_surface_gallery_floating.png"), gallery.grab());
		}
		SurfaceTheme::setComposerStyle(ComposerStyle::DockedBar);
		{
			SurfaceGalleryWidget gallery(ComposerStyle::DockedBar);
			gallery.ensurePolished();
			recordCapture(QStringLiteral("05_surface_gallery_docked.png"), gallery.grab());
		}
		SurfaceTheme::setComposerStyle(ComposerStyle::FloatingPill);
		{
			UnifiedInboxPreviewWidget inbox;
			inbox.ensurePolished();
			recordCapture(QStringLiteral("06_unified_inbox_preview.png"), inbox.grab());
		}
		{
			FolderRailAndBrandAuditWidget brandAudit;
			brandAudit.ensurePolished();
			recordCapture(QStringLiteral("07_folder_rail_docked_and_brand.png"), brandAudit.grab());
		}

		// 4. Layer A: Real pre-login dialogs inside primary window (sequential via short timers)
		auto *mainWin = Core::App().activeWindow()
			? static_cast<QWidget*>(Core::App().activeWindow()->widget())
			: nullptr;
		if (mainWin) {
			mainWin->resize(1040, 720);
			mainWin->show();
		}

		auto state = std::make_shared<std::pair<QJsonObject, QJsonArray>>(report, captures);
		const auto finishAll = [outputDir, state] {
			state->first.insert(QStringLiteral("captures"), state->second);
			state->first.insert(QStringLiteral("ok"), true);
			QFile rf(outputDir + QStringLiteral("/visual-report.json"));
			if (rf.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
				rf.write(QJsonDocument(state->first).toJson(QJsonDocument::Indented));
				rf.close();
			}
			QTimer::singleShot(150, [] {
				Core::Quit();
			});
		};

		auto grabMain = [outputDir, state](const QString &name) {
			if (auto *win = Core::App().activeWindow()) {
				const auto w = win->widget();
				const QPixmap pm = w->grab();
				const QString outPath = outputDir + QLatin1Char('/') + name;
				const bool saved = !pm.isNull() && pm.save(outPath, "PNG");
				QJsonObject item;
				item.insert(QStringLiteral("file"), name);
				item.insert(QStringLiteral("ok"), saved);
				item.insert(QStringLiteral("width"), pm.width());
				item.insert(QStringLiteral("height"), pm.height());
				state->second.append(item);
			}
		};

		// Step A1: Theme Studio
		ShowThemeStudioBox(nullptr, mainWin);
		QTimer::singleShot(450, [mainWin, state, grabMain, finishAll] {
			grabMain(QStringLiteral("01_theme_studio.png"));
			if (auto *win = Core::App().activeWindow()) {
				win->hideLayer(anim::type::instant);
			}
			// Step A2: Font Manager
			ShowFontManagerBox(nullptr, mainWin);
			QTimer::singleShot(450, [mainWin, state, grabMain, finishAll] {
				grabMain(QStringLiteral("02_font_manager.png"));
				if (auto *win = Core::App().activeWindow()) {
					win->hideLayer(anim::type::instant);
				}
				// Step A3: AI Model Hub
				ShowAiModelHubBox(nullptr, mainWin);
				QTimer::singleShot(450, [mainWin, state, grabMain, finishAll] {
					grabMain(QStringLiteral("03_ai_model_hub.png"));
					if (auto *win = Core::App().activeWindow()) {
						win->hideLayer(anim::type::instant);
					}
					// Step A4: OLED Midnight modal isolation + uniform colors + rounded inputs + slider audit
					std::array<std::optional<QColor>, SurfaceTheme::kRoleCount> oledMidnight = {
						QColor(0x06, 0x07, 0x0A), // SidebarBg
						QColor(0x14, 0x22, 0x30), // SidebarActiveBg
						QColor(0x0A, 0x0B, 0x0E), // HeaderBg
						QColor(0x10, 0x13, 0x18), // ComposerBg
						QColor(0x13, 0x16, 0x1D), // IncomingBubbleBg
						QColor(0x0E, 0x30, 0x48), // OutgoingBubbleBg
						QColor(0x38, 0xBD, 0xF8), // AccentColor
						QColor(0xF1, 0xF5, 0xF9), // PrimaryTextFg
						QColor(0x00, 0x00, 0x00), // FolderRailBg
						QColor(0x0C, 0x0E, 0x14), // ElevatedSurfaceBg
						QColor(0x16, 0x1A, 0x22), // MutedSurfaceBg
						QColor(0x94, 0xA3, 0xB8), // SecondaryTextFg
					};
					SurfaceTheme::applyPaletteBatch(oledMidnight, true);
					if (auto *win = Core::App().activeWindow()) {
						win->show(Box([state](not_null<::Ui::GenericBox*> box) {
							box->setTitle(rpl::single(QStringLiteral("OLED Modal · Inputs & Scale Slider Audit")));
							box->setWidth(st::boxWideWidth);
							const auto c = box->verticalLayout();
							::Ui::AddSubsectionTitle(c, rpl::single(QStringLiteral("Uniform Surface & Spark Mark")));
							const auto sparkBtn = ::Settings::AddButtonWithIcon(
								c,
								rpl::single(QStringLiteral("Spark Settings")),
								st::settingsButton,
								{});
							AddSparkStarIcon(sparkBtn, false);
							::Settings::AddButtonWithIcon(
								c,
								rpl::single(QStringLiteral("Enable Mention & Keyword Radar")),
								st::settingsButton,
								{ &st::menuIconNotifications })->toggleOn(rpl::single(true));
							::Settings::AddButtonWithIcon(
								c,
								rpl::single(QStringLiteral("Track @Mentions & Replies")),
								st::settingsButton,
								{ &st::menuIconChats })->toggleOn(rpl::single(true));
							::Ui::AddSkip(c);
							::Ui::AddSubsectionTitle(c, rpl::single(QStringLiteral("Rounded Input Fields")));
							const auto f1 = c->add(
								object_ptr<::Ui::InputField>(
									c,
									RoundedInputFieldStyle(),
									::Ui::InputField::Mode::SingleLine,
									rpl::single(QStringLiteral("Keyword or QRegularExpression pattern..."))),
								st::boxRowPadding);
							Q_UNUSED(f1);
							::Ui::AddSkip(c);
							const auto f2 = c->add(
								object_ptr<::Ui::InputField>(
									c,
									RoundedInputFieldStyle(),
									::Ui::InputField::Mode::SingleLine,
									rpl::single(QStringLiteral("Search radar hits..."))),
								st::boxRowPadding);
							f2->setFocusFast();
							::Ui::AddSkip(c);
							::Ui::AddSubsectionTitle(c, rpl::single(QStringLiteral("Default interface scale (Zero Wallpaper Hole)")));
							auto swl = ::Settings::MakeSliderWithLabel(
								c,
								st::settingsScale,
								st::settingsScaleLabel,
								st::normalFont->spacew * 2,
								st::settingsScaleLabel.style.font->width("300%"),
								true);
							swl.slider->setValue(0.25);
							swl.label->setText(QStringLiteral("100%"));
							c->add(std::move(swl.widget), st::settingsBigScalePadding);
							box->addButton(rpl::single(QStringLiteral("Close")), [=] { box->closeBox(); });

							// Probe paintBehindWidget inside a real GenericBox modal: MUST return false!
							QImage probeImg(32, 32, QImage::Format_ARGB32_Premultiplied);
							QPainter probeP(&probeImg);
							const bool blocked = !SurfaceTheme::paintBehindWidget(
								probeP,
								c.get(),
								QRect(0, 0, 32, 32),
								st::boxBg->c,
								true);
							probeP.end();
							state->first.insert(QStringLiteral("modal_wallpaper_blocked"), blocked);
						}));
					}
					QTimer::singleShot(450, [grabMain, finishAll] {
						grabMain(QStringLiteral("08_oled_modal_inputs_slider.png"));
						if (auto *win = Core::App().activeWindow()) {
							win->hideLayer(anim::type::instant);
						}
						finishAll();
					});
				});
			});
		});
	});
}

} // namespace Spark::Ui

#endif // SPARK_DESKTOP_BUILD
