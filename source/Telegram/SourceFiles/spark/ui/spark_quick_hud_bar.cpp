// Spark Desktop - Monochrome vector Quick HUD bottom bar (5 native st::menuIcon* items).
#include "spark/ui/spark_quick_hud_bar.h"

#if defined(SPARK_DESKTOP_BUILD)
#include "core/application.h"
#include "data/data_session.h"
#include "dialogs/dialogs_indexed_list.h"
#include "dialogs/dialogs_main_list.h"
#include "dialogs/dialogs_row.h"
#include "history/history.h"
#include "main/main_account.h"
#include "main/main_domain.h"
#include "main/main_session.h"
#include "spark/features/spark_media_radar.h"
#include "spark/features/spark_nextgen.h"
#include "spark/spark_host.h"
#include "spark/spark_i18n.h"
#include "spark/spark_settings.h"
#include "spark/ui/spark_batch3_ui.h"
#include "spark/ui/spark_nextgen_ui.h"
#include "spark/ui/spark_theme_studio.h"
#include "styles/style_dialogs.h"
#include "styles/style_menu_icons.h"
#include "styles/style_widgets.h"
#include "ui/painter.h"
#include "window/window_session_controller.h"

#include <crl/crl_on_main.h>

#include <algorithm>
#include <array>

namespace Spark::Ui {
namespace {

constexpr int kHudItemCount = 5;

struct HudItemSpec final {
	const style::icon *icon;
	const char *en;
	const char *ru;
	const char *de;
};

const std::array<HudItemSpec, kHudItemCount> &HudItems() {
	static const std::array<HudItemSpec, kHudItemCount> kItems = { {
		{ &st::menuIconStealth, "Ghost Mode (Toggle)", "Режим призрака (вкл/выкл)", "Geistermodus (ein/aus)" },
		{ &st::menuIconNotifications, "Keyword & Mention Radar", "Радар упоминаний и слов", "Erwähnungs- & Keyword-Radar" },
		{ &st::menuIconHourglass, "Snoozed Chats", "Отложенные чаты", "Zurückgestellte Chats" },
		{ &st::menuIconChats, "All Accounts Unread Inbox", "Общие уведомления всех аккаунтов", "Posteingang aller Konten" },
		{ &st::menuIconSoundOn, "Floating Audio Mini-Player", "Мини-плеер поверх окон", "Audio-Miniplayer" },
	} };
	return kItems;
}

[[nodiscard]] int ComputeTotalUnreadAcrossAccounts() {
	if (!Core::IsAppLaunched()) {
		return 0;
	}
	int total = 0;
	for (const auto &entry : Core::App().domain().accounts()) {
		if (!entry.account || !entry.account->sessionExists()) {
			continue;
		}
		auto &session = entry.account->session();
		const auto list = session.data().chatsList();
		if (!list) {
			continue;
		}
		for (const auto &row : list->indexed()->all()) {
			const auto history = row->history();
			if (!history || history->muted()) {
				continue;
			}
			const int count = history->unreadCount();
			if (count > 0) {
				total += count;
				if (total >= 999) {
					return 999;
				}
			}
		}
	}
	return total;
}

} // namespace

QuickHudBar::QuickHudBar(
	QWidget *parent,
	Window::SessionController *controller)
: ::Ui::RpWidget(parent)
, _controller(controller) {
	setMouseTracking(true);
	setCursor(style::cur_pointer);
	resize(width(), style::ConvertScale(34));
	refreshState();

	const auto weak = base::make_weak(this);
	Spark::SparkSettings::changes(
	) | rpl::on_next([=](const QString &) {
		crl::on_main(weak, [=] {
			refreshState();
		});
	}, lifetime());
	Spark::MediaRadar::radarChanged(
	) | rpl::on_next([=] {
		crl::on_main(weak, [=] {
			refreshState();
		});
	}, lifetime());
	Spark::MediaRadar::radarHitRecorded(
	) | rpl::on_next([=](const Spark::RadarHit &) {
		crl::on_main(weak, [=] {
			refreshState();
		});
	}, lifetime());
	Spark::ThemeStudio::studioChanged(
	) | rpl::on_next([=] {
		crl::on_main(weak, [=] {
			update();
		});
	}, lifetime());
}

void QuickHudBar::setPreviewCounts(
		bool ghostActive,
		int radarCount,
		int snoozeCount,
		int unreadTotal) {
	_ghostActive = ghostActive;
	_radarCount = radarCount;
	_snoozeCount = snoozeCount;
	_unreadTotal = unreadTotal;
	update();
}

void QuickHudBar::refreshState() {
	_ghostActive = (Spark::SparkSettings::ghostSubModes() != 0U);
	if (_controller) {
		const auto accountId = static_cast<Spark::AccountId>(
			_controller->session().userId().bare);
		_radarCount = static_cast<int>(
			Spark::MediaRadar::radarHits(accountId, {}, 99).size());
		_snoozeCount = static_cast<int>(
			Spark::NextGen::listSnoozedChats(accountId).size());
		_unreadTotal = ComputeTotalUnreadAcrossAccounts();
	}
	update();
}

int QuickHudBar::indexAt(QPoint pt) const {
	const int padX = style::ConvertScale(6);
	const int availW = std::max(1, width() - padX * 2);
	const int relX = pt.x() - padX;
	if (relX < 0 || relX >= availW) {
		return -1;
	}
	return std::clamp((relX * kHudItemCount) / availW, 0, kHudItemCount - 1);
}

QString QuickHudBar::tooltipFor(int index) const {
	if (index < 0 || index >= kHudItemCount) {
		return QString();
	}
	const auto &item = HudItems()[index];
	QString base = Spark::Tr(item.en, item.ru, item.de);
	const int badge = badgeCountFor(index);
	if (badge > 0) {
		base += QStringLiteral(" (%1)").arg(badge);
	}
	return base;
}

int QuickHudBar::badgeCountFor(int index) const {
	switch (index) {
	case 1: return _radarCount;
	case 2: return _snoozeCount;
	case 3: return _unreadTotal;
	default: return 0;
	}
}

bool QuickHudBar::isActiveFor(int index) const {
	switch (index) {
	case 0: return _ghostActive;
	case 1: return _radarCount > 0;
	case 2: return _snoozeCount > 0;
	case 3: return _unreadTotal > 0;
	default: return false;
	}
}

void QuickHudBar::paintEvent(QPaintEvent *e) {
	Painter p(this);
	const auto r = rect();
	if (!Spark::ThemeStudio::paintBehindWidget(
			p,
			this,
			e->rect(),
			st::dialogsBg->c,
			true,
			Spark::ThemeSurfaceKind::Sidebar)) {
		p.fillRect(r, st::dialogsBg);
	}

	// Subtle top hairline divider
	QColor divider = st::windowFg->c;
	divider.setAlpha(20);
	p.fillRect(0, 0, width(), st::lineWidth, divider);

	const int padX = style::ConvertScale(6);
	const int padY = style::ConvertScale(3);
	const int availW = std::max(1, width() - padX * 2);
	const int cellW = std::max(1, availW / kHudItemCount);
	const int cellH = std::max(1, height() - padY * 2);
	const int radius = style::ConvertScale(7);

	PainterHighQualityEnabler hq(p);
	const auto &items = HudItems();

	for (int i = 0; i < kHudItemCount; ++i) {
		const QRect cell(
			padX + i * cellW + style::ConvertScale(2),
			padY,
			std::max(1, cellW - style::ConvertScale(4)),
			cellH);
		const bool toggleActive = (i == 0 && _ghostActive);
		const int badge = badgeCountFor(i);
		const bool hovered = (i == _hovered);

		if (toggleActive || hovered) {
			QColor bg = toggleActive ? st::windowBgActive->c : st::windowFg->c;
			bg.setAlpha(toggleActive ? (hovered ? 66 : 44) : 22);
			p.setPen(Qt::NoPen);
			p.setBrush(bg);
			p.drawRoundedRect(cell, radius, radius);
		}

		const QColor iconColor = toggleActive
			? st::windowActiveTextFg->c
			: ((hovered || badge > 0) ? st::windowFg->c : st::windowSubTextFg->c);
		const auto *icon = items[i].icon;
		if (icon) {
			QRect iconBox = cell;
			if (badge > 0) {
				iconBox.translate(-style::ConvertScale(6), 0);
			}
			icon->paintInCenter(p, iconBox, iconColor);
		}

		if (badge > 0) {
			const QString badgeText = (badge > 99)
				? QStringLiteral("99+")
				: QString::number(badge);
			QFont f = st::dialogsDateFont->f;
			f.setPixelSize(std::max(8, style::ConvertScale(9)));
			f.setWeight(QFont::DemiBold);
			p.setFont(f);
			const QFontMetrics fm(f);
			const int bw = std::max(style::ConvertScale(14), fm.horizontalAdvance(badgeText) + style::ConvertScale(6));
			const int bh = style::ConvertScale(13);
			const QRect badgeRect(
				std::min(cell.right() - bw - style::ConvertScale(2), cell.center().x() + style::ConvertScale(4)),
				cell.top() + style::ConvertScale(2),
				bw,
				bh);
			p.setPen(Qt::NoPen);
			p.setBrush(st::dialogsUnreadBg);
			p.drawRoundedRect(badgeRect, bh / 2.0, bh / 2.0);
			p.setPen(st::dialogsUnreadFg);
			p.drawText(badgeRect, Qt::AlignCenter, badgeText);
		}
	}
}

void QuickHudBar::mouseMoveEvent(QMouseEvent *e) {
	const int idx = indexAt(e->pos());
	if (idx != _hovered) {
		_hovered = idx;
		setToolTip(tooltipFor(idx));
		update();
	}
}

void QuickHudBar::leaveEventHook(QEvent *) {
	if (_hovered != -1) {
		_hovered = -1;
		setToolTip(QString());
		update();
	}
}

void QuickHudBar::mouseReleaseEvent(QMouseEvent *e) {
	if (e->button() != Qt::LeftButton || !_controller) {
		return;
	}
	const int idx = indexAt(e->pos());
	const auto accountId = static_cast<Spark::AccountId>(
		_controller->session().userId().bare);
	switch (idx) {
	case 0: {
		const bool nextOn = (Spark::SparkSettings::ghostSubModes() == 0U);
		Spark::SparkSettings::setGhostSubModes(
			nextOn ? Spark::kAllGhostSubModes : 0U);
		if (nextOn && accountId != 0 && Spark::hasHost(accountId)) {
			Spark::host(accountId).sendAccountUpdateStatus(true);
		}
		_controller->showToast(nextOn
			? Spark::Tr("Ghost Mode enabled.", "Режим призрака включён.", "Geistermodus aktiviert.")
			: Spark::Tr("Ghost Mode disabled.", "Режим призрака выключен.", "Geistermodus deaktiviert."));
		break;
	}
	case 1:
		Spark::Ui::ShowRadarFeedBox(_controller);
		break;
	case 2:
		Spark::Ui::ShowSnoozedChatsBox(_controller);
		break;
	case 3:
		Spark::Ui::ShowUnifiedUnreadInboxBox(_controller);
		break;
	case 4:
		Spark::Ui::ToggleAudioMiniPlayer();
		break;
	default:
		break;
	}
	refreshState();
}

} // namespace Spark::Ui
#endif // SPARK_DESKTOP_BUILD
