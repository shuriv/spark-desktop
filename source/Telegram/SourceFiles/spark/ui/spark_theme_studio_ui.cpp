// Spark Desktop - Theme & Wallpaper Studio 3.0 UI (6 restrained presets,
// switchable composer style, crash-safe wallpaper picker, 5 glass opacity sliders,
// grouped 12 semantic color roles, WCAG contrast warning, and Reset to Safe Theme).
#include "spark/ui/spark_theme_studio_ui.h"

#include "spark/spark_i18n.h"
#include "spark/theme/spark_surface_theme.h"
#include "spark/theme/spark_wallpaper_engine.h"

#if defined(SPARK_DESKTOP_BUILD)
#include "boxes/abstract_box.h"
#include "core/application.h"
#include "core/file_utilities.h"
#include "lang/lang_keys.h"
#include "settings/settings_common.h"
#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "styles/style_settings.h"
#include "styles/style_widgets.h"
#include "ui/abstract_button.h"
#include "ui/layers/generic_box.h"
#include "ui/painter.h"
#include "ui/rp_widget.h"
#include "ui/toast/toast.h"
#include "ui/vertical_list.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/color_editor.h"
#include "ui/widgets/continuous_sliders.h"
#include "ui/widgets/labels.h"
#include "ui/wrap/slide_wrap.h"
#include "ui/wrap/vertical_layout.h"
#include "window/window_controller.h"
#include "window/window_session_controller.h"

#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QPointer>
#include <QtCore/QSaveFile>
#include <QtCore/QTimer>
#include <QtGui/QMouseEvent>
#include <QtGui/QPainterPath>

#include <crl/crl_on_main.h>

#include <algorithm>
#include <array>
#include <memory>

namespace Spark::Ui {
namespace {

constexpr crl::time kLiveColorPreviewIntervalMs = 33;

enum class RoleGroup : int {
	Navigation = 0,
	ChatComposer = 1,
	PopupsMenus = 2,
	TextAccent = 3,
};

struct RoleDescriptor final {
	UiElementColorRole role;
	RoleGroup group;
	const char *en;
	const char *ru;
	const char *de;
};

constexpr std::array<RoleDescriptor, SurfaceTheme::kRoleCount> kRoleDescriptors = { {
	// Navigation
	{ UiElementColorRole::FolderRailBg, RoleGroup::Navigation, "Folder Rail (Left Bar)", "Панель папок (слева)", "Ordnerleiste (Links)" },
	{ UiElementColorRole::SidebarBg, RoleGroup::Navigation, "Chat List & Sidebar", "Список чатов и сайдбар", "Chatliste & Seitenleiste" },
	{ UiElementColorRole::SidebarActiveBg, RoleGroup::Navigation, "Active Chat Row", "Выбранный чат", "Aktiver Chat" },
	{ UiElementColorRole::HeaderBg, RoleGroup::Navigation, "Header, Pinned & Title Bar", "Шапка, закреп и заголовок", "Kopf-, Pin- & Titelleiste" },
	// Chat & Composer
	{ UiElementColorRole::ComposerBg, RoleGroup::ChatComposer, "Message Composer", "Поле ввода сообщения", "Eingabefeld" },
	{ UiElementColorRole::IncomingBubbleBg, RoleGroup::ChatComposer, "Incoming Bubble", "Входящее сообщение", "Eingehende Nachricht" },
	{ UiElementColorRole::OutgoingBubbleBg, RoleGroup::ChatComposer, "Outgoing Bubble", "Исходящее сообщение", "Ausgehende Nachricht" },
	// Popups & Menus
	{ UiElementColorRole::ElevatedSurfaceBg, RoleGroup::PopupsMenus, "Menus & Dialogs", "Контекстные меню и окна", "Menüs & Dialoge" },
	{ UiElementColorRole::MutedSurfaceBg, RoleGroup::PopupsMenus, "Inputs, Unread Bar & Badges", "Поиск, полоса непрочитанного", "Suche, Trenner & Badges" },
	// Text & Accent
	{ UiElementColorRole::AccentColor, RoleGroup::TextAccent, "Accent & Reply Bars", "Акцент и полосы цитат", "Akzent & Antwortleisten" },
	{ UiElementColorRole::PrimaryTextFg, RoleGroup::TextAccent, "Primary Text", "Основной текст", "Haupttext" },
	{ UiElementColorRole::SecondaryTextFg, RoleGroup::TextAccent, "Secondary Text & Icons", "Вторичный текст и иконки", "Sekundärtext & Symbole" },
} };

struct ThemePreset final {
	const char *en;
	const char *ru;
	const char *de;
	// Order matches UiElementColorRole 0..11:
	// 0:SidebarBg, 1:SidebarActiveBg, 2:HeaderBg, 3:ComposerBg,
	// 4:IncomingBubbleBg, 5:OutgoingBubbleBg, 6:AccentColor, 7:PrimaryTextFg,
	// 8:FolderRailBg, 9:ElevatedSurfaceBg, 10:MutedSurfaceBg, 11:SecondaryTextFg
	std::array<uint32_t, SurfaceTheme::kRoleCount> rgb;
};

// 6 restrained, high-contrast desktop presets .
constexpr std::array<ThemePreset, 6> kCuratedPresets = { {
	{
		"Discord Frost",
		"Discord Мороз",
		"Discord Frost",
		{
			0x2B2D31u, 0x404249u, 0x232428u, 0x383A40u,
			0x313338u, 0x3B428Au, 0x5865F2u, 0xF2F3F5u,
			0x1E1F22u, 0x1E1F22u, 0x383A40u, 0x949BA4u,
		},
	},
	{
		"Graphite Slate",
		"Графит и сланец",
		"Graphit-Schiefer",
		{
			0x181A1Fu, 0x282C34u, 0x14161Au, 0x21242Bu,
			0x22262Eu, 0x243B55u, 0x60A5FAu, 0xECEFF4u,
			0x111317u, 0x1A1D23u, 0x262A33u, 0x9CA3AFu,
		},
	},
	{
		"OLED Midnight",
		"OLED Полночь",
		"OLED Mitternacht",
		{
			0x06070Au, 0x142230u, 0x0A0B0Eu, 0x101318u,
			0x13161Du, 0x0E3048u, 0x38BDF8u, 0xF1F5F9u,
			0x000000u, 0x0C0E14u, 0x161A22u, 0x94A3B8u,
		},
	},
	{
		"Catppuccin Mocha",
		"Catppuccin Мокко",
		"Catppuccin Mocha",
		{
			0x1E1E2Eu, 0x313244u, 0x181825u, 0x262638u,
			0x2A2B3Cu, 0x433860u, 0xB4BEFEu, 0xCDD6F4u,
			0x11111Bu, 0x181825u, 0x313244u, 0xA6ADC8u,
		},
	},
	{
		"Nord Glass",
		"Nord Стекло",
		"Nord Glas",
		{
			0x2E3440u, 0x434C5Eu, 0x242933u, 0x363D4Bu,
			0x3B4252u, 0x354F61u, 0x88C0D0u, 0xECEFF4u,
			0x1F242Du, 0x242933u, 0x3B4252u, 0xA5B1C2u,
		},
	},
	{
		"Rose Pine",
		"Rose Pine",
		"Rose Pine",
		{
			0x1F1D2Eu, 0x2A273Fu, 0x191724u, 0x26233Au,
			0x26233Au, 0x44354Eu, 0xC4A7E7u, 0xE0DEF4u,
			0x14121Eu, 0x191724u, 0x2E2A45u, 0x908CAAu,
		},
	},
} };

[[nodiscard]] QColor RgbHexColor(uint32_t rgb) {
	return QColor(
		int((rgb >> 16) & 0xFFu),
		int((rgb >> 8) & 0xFFu),
		int(rgb & 0xFFu));
}

[[nodiscard]] bool IsPresetActive(const ThemePreset &preset) {
	if (!SurfaceTheme::customColorsEnabled()) {
		return false;
	}
	for (int i = 0; i < SurfaceTheme::kRoleCount; ++i) {
		const auto current = SurfaceTheme::elementColor(static_cast<UiElementColorRole>(i));
		if (!current || !current->isValid()) {
			return false;
		}
		if (current->rgb() != RgbHexColor(preset.rgb[i]).rgb()) {
			return false;
		}
	}
	return true;
}

void ShowStudioBox(
		Window::SessionController *controller,
		QWidget *contextWidget,
		object_ptr<::Ui::BoxContent> box) {
	if (controller) {
		controller->show(std::move(box), ::Ui::LayerOption::KeepOther);
		return;
	}
	if (contextWidget && Core::IsAppLaunched()) {
		if (const auto window = Core::App().findWindow(contextWidget)) {
			window->show(std::move(box), ::Ui::LayerOption::KeepOther);
			return;
		}
	}
	::Ui::show(std::move(box), ::Ui::LayerOption::KeepOther);
}

void ShowStudioToast(
		Window::SessionController *controller,
		QWidget *contextWidget,
		const QString &text) {
	if (controller) {
		controller->showToast(text);
		return;
	}
	if (contextWidget && Core::IsAppLaunched()) {
		if (const auto window = Core::App().findWindow(contextWidget)) {
			window->showToast(text);
			return;
		}
	}
	if (contextWidget && contextWidget->window()) {
		::Ui::Toast::Show(contextWidget->window(), text);
	} else {
		::Ui::Toast::Show(text);
	}
}

void PaintCheckerboard(QPainter &p, const QRect &rect, int cell = 5) {
	p.save();
	p.setClipRect(rect, Qt::IntersectClip);
	for (int y = rect.top(); y < rect.bottom(); y += cell) {
		for (int x = rect.left(); x < rect.right(); x += cell) {
			const bool even = (((x - rect.left()) / cell) + ((y - rect.top()) / cell)) % 2 == 0;
			p.fillRect(x, y, cell, cell, even ? QColor(215, 215, 215) : QColor(165, 165, 165));
		}
	}
	p.restore();
}

void OpenRoleColorEditorBox(
		Window::SessionController *controller,
		QWidget *contextWidget,
		const RoleDescriptor &desc) {
	const auto role = desc.role;
	const auto originalCustom = SurfaceTheme::elementColor(role);
	const auto originalEnabled = SurfaceTheme::customColorsEnabled();
	const auto initialColor = (originalCustom && originalCustom->isValid())
		? *originalCustom
		: SurfaceTheme::resolvedRoleColor(role);
	const auto title = Spark::Tr(desc.en, desc.ru, desc.de);

	ShowStudioBox(
		controller,
		contextWidget,
		Box([=](not_null<::Ui::GenericBox*> colorBox) {
			const auto editor = colorBox->addRow(object_ptr<ColorEditor>(
				colorBox,
				ColorEditor::Mode::RGBA,
				initialColor));

			const auto settled = std::make_shared<bool>(false);
			const auto pendingPreview = std::make_shared<QColor>();
			const auto lastPreviewMs = std::make_shared<crl::time>(0);
			const auto previewTimer = ::Ui::CreateChild<QTimer>(editor);
			previewTimer->setSingleShot(true);

			const auto applyPreviewNow = [=](const QColor &c) {
				if (*settled || !c.isValid()) {
					return;
				}
				*lastPreviewMs = crl::now();
				SurfaceTheme::previewElementColorLive(role, c, true);
			};

			QObject::connect(previewTimer, &QTimer::timeout, [=] {
				if (!*settled && pendingPreview->isValid()) {
					applyPreviewNow(*pendingPreview);
				}
			});

			editor->colorValue(
			) | rpl::skip(1) | rpl::on_next([=](const QColor &liveColor) {
				if (*settled || !liveColor.isValid()) {
					return;
				}
				*pendingPreview = liveColor;
				const auto now = crl::now();
				if (now - *lastPreviewMs >= kLiveColorPreviewIntervalMs) {
					previewTimer->stop();
					applyPreviewNow(liveColor);
				} else if (!previewTimer->isActive()) {
					previewTimer->start(int(kLiveColorPreviewIntervalMs));
				}
			}, editor->lifetime());

			const auto revertIfUnsettled = [=] {
				if (*settled) {
					return;
				}
				*settled = true;
				SurfaceTheme::previewElementColorLive(role, originalCustom, originalEnabled);
			};

			colorBox->boxClosing() | rpl::on_next([=] {
				previewTimer->stop();
				revertIfUnsettled();
			}, colorBox->lifetime());
			colorBox->lifetime().add([=] {
				revertIfUnsettled();
			});

			const auto apply = [=] {
				*settled = true;
				previewTimer->stop();
				SurfaceTheme::commitElementColorState(role, editor->color(), true);
				colorBox->closeBox();
			};
			editor->submitRequests() | rpl::on_next(apply, editor->lifetime());

			colorBox->setFocusCallback([=] { editor->setInnerFocus(); });
			colorBox->setTitle(title);
			colorBox->setWidth(editor->width());
			colorBox->addButton(
				Spark::TrValue("Apply Color", "Применить цвет", "Farbe anwenden"),
				apply);
			colorBox->addButton(tr::lng_cancel(), [=] {
				previewTimer->stop();
				revertIfUnsettled();
				colorBox->closeBox();
			});
			colorBox->addLeftButton(
				Spark::TrValue("Reset Element", "Сбросить элемент", "Zurücksetzen"),
				[=] {
					*settled = true;
					previewTimer->stop();
					SurfaceTheme::commitElementColorState(role, std::nullopt, originalEnabled);
					colorBox->closeBox();
				});
		}));
}

} // namespace

void ShowThemeStudioBox(
		Window::SessionController *controller,
		QWidget *fallbackParent) {
	SurfaceTheme::ensureInitialized();

	ShowStudioBox(
		controller,
		fallbackParent,
		Box([=](not_null<::Ui::GenericBox*> box) {
			box->setTitle(Spark::TrValue(
				"Theme & Wallpaper Studio",
				"Студия тем и обоев",
				"Design- & Hintergrundstudio"));
			box->setWidth(style::ConvertScale(460));
			box->addButton(
				Spark::TrValue("Close", "Закрыть", "Schließen"),
				[=] {
					box->closeBox();
				});
			// Always-accessible recovery escape hatch on the left button slot.
			box->addLeftButton(
				Spark::TrValue(
					"Reset to Safe Theme",
					"Безопасный сброс",
					"Sicher zurücksetzen"),
				[=] {
					SurfaceTheme::resetToSafeTheme();
					ShowStudioToast(
						controller,
						box.get(),
						Spark::Tr(
							"Restored safe readable theme defaults.",
							"Восстановлена безопасная читаемая тема.",
							"Sicheres, gut lesbares Standarddesign wiederhergestellt."));
				});

			const auto container = box->verticalLayout();
			const auto hoveredRole = box->lifetime().make_state<rpl::variable<int>>(-1);

			// Inline WCAG Contrast Readability Warning
			{
				auto warnInner = object_ptr<::Ui::VerticalLayout>(container);
				const auto warnText = box->lifetime().make_state<rpl::variable<QString>>(QString());
				const auto warnLabel = warnInner->add(
					object_ptr<::Ui::FlatLabel>(
						warnInner.data(),
						warnText->value(),
						st::boxDividerLabel),
					st::boxRowPadding + QMargins(0, 4, 0, 6));
				warnLabel->setTextColorOverride(st::boxTextFgError->c);
				const auto warnWrap = container->add(
					object_ptr<::Ui::SlideWrap<::Ui::VerticalLayout>>(
						container,
						std::move(warnInner)));

				const auto syncWarning = [=] {
					if (const auto w = SurfaceTheme::checkReadabilityWarning()) {
						*warnText = Spark::Tr(
							"Low contrast warning (%1: %2:1 — recommended >= 4.5:1). Use Reset to Safe Theme if text becomes hard to read.",
							"Низкий контраст (%1: %2:1 — рекомендуется >= 4.5:1). Нажмите «Безопасный сброс», если текст плохо читается.",
							"Geringer Kontrast (%1: %2:1 — empfohlen >= 4,5:1). Nutzen Sie „Sicher zurücksetzen“.")
							.arg(w->surfaceLabel)
							.arg(QString::number(w->ratio, 'f', 2));
						warnWrap->toggle(true, anim::type::instant);
					} else {
						warnWrap->toggle(false, anim::type::instant);
					}
				};
				syncWarning();
				SurfaceTheme::changes() | rpl::on_next(syncWarning, warnWrap->lifetime());
			}

			// Live proportional preview (16:9 desktop mockup, drag to adjust wallpaper focal point)
			{
				const int previewH = style::ConvertScale(232);
				const auto preview = container->add(
					object_ptr<::Ui::RpWidget>(container),
					st::boxRowPadding + QMargins(0, 4, 0, 8));
				preview->resize(st::boxWideWidth, previewH);
				preview->setMinimumHeight(previewH);
				preview->setCursor(style::cur_pointer);

				struct PreviewDragState {
					bool dragging = false;
					QPoint startPos;
					int startOx = 0;
					int startOy = 0;
					crl::time lastFramePaintMs = 0;
				};
				const auto drag = preview->lifetime().make_state<PreviewDragState>();

				preview->events() | rpl::on_next([=](not_null<QEvent*> ev) {
					if (!WallpaperEngine::hasActiveWallpaper()) {
						drag->dragging = false;
						return;
					}
					if (ev->type() == QEvent::MouseButtonPress) {
						const auto *me = static_cast<QMouseEvent*>(ev.get());
						if (me->button() == Qt::LeftButton) {
							drag->dragging = true;
							drag->startPos = me->pos();
							drag->startOx = WallpaperEngine::offsetXPercent();
							drag->startOy = WallpaperEngine::offsetYPercent();
						}
					} else if (ev->type() == QEvent::MouseMove && drag->dragging) {
						const auto *me = static_cast<QMouseEvent*>(ev.get());
						const int dx = me->pos().x() - drag->startPos.x();
						const int dy = me->pos().y() - drag->startPos.y();
						const int w = std::max(1, preview->width());
						const int h = std::max(1, preview->height());
						WallpaperEngine::setOffsetXPercent(
							std::clamp(drag->startOx + (dx * 220) / w, -100, 100));
						WallpaperEngine::setOffsetYPercent(
							std::clamp(drag->startOy + (dy * 220) / h, -100, 100));
						preview->update();
					} else if (ev->type() == QEvent::MouseButtonRelease) {
						drag->dragging = false;
					}
				}, preview->lifetime());

				SurfaceTheme::changes() | rpl::on_next([=] {
					preview->update();
				}, preview->lifetime());
				WallpaperEngine::framesChanged() | rpl::on_next([=] {
					const auto now = crl::now();
					if (now - drag->lastFramePaintMs >= 33) {
						drag->lastFramePaintMs = now;
						preview->update();
					}
				}, preview->lifetime());
				hoveredRole->changes() | rpl::on_next([=](int) {
					preview->update();
				}, preview->lifetime());

				preview->paintRequest() | rpl::on_next([=](QRect) {
					Painter p(preview);
					auto hq = PainterHighQualityEnabler(p);
					const auto bounds = preview->rect();
					QPainterPath clipPath;
					clipPath.addRoundedRect(bounds, st::roundRadiusLarge, st::roundRadiusLarge);
					p.setClipPath(clipPath);

					const int railW = std::max(24, bounds.width() / 16);
					const int sideW = std::max(96, bounds.width() / 4);
					const int chatLeft = railW + sideW;
					const int chatW = std::max(60, bounds.width() - chatLeft);
					const int hdrH = 26;
					const int pinH = 16;
					const int compH = 34;

					const QRect railRect(0, 0, railW, bounds.height());
					const QRect sideRect(railW, 0, sideW, bounds.height());
					const QRect hdrRect(chatLeft, 0, chatW, hdrH);
					const QRect pinRect(chatLeft, hdrH, chatW, pinH);
					const QRect chatRect(chatLeft, hdrH + pinH, chatW, bounds.height() - hdrH - pinH - compH);
					const QRect compArea(chatLeft, bounds.height() - compH, chatW, compH);
					const QRect fullChatCol(chatLeft, 0, chatW, bounds.height());

					const bool hasWp = WallpaperEngine::hasActiveWallpaper();
					const bool chatOnly = (WallpaperEngine::scope() == WallpaperScope::ChatOnly);

					p.fillRect(bounds, st::windowBg);
					if (hasWp) {
						if (chatOnly) {
							const auto pix = WallpaperEngine::renderPreviewPixmap(
								fullChatCol.size(),
								preview->devicePixelRatioF());
							if (!pix.isNull()) {
								p.drawPixmap(fullChatCol.topLeft(), pix);
							}
						} else {
							const auto pix = WallpaperEngine::renderPreviewPixmap(
								bounds.size(),
								preview->devicePixelRatioF());
							if (!pix.isNull()) {
								p.drawPixmap(bounds.topLeft(), pix);
							}
						}
					}

					const auto alphaOf = [](int pct) {
						return std::clamp(pct * 255 / 100, 0, 255);
					};
					const auto withA = [&](const QColor &c, int pct) {
						return QColor(c.red(), c.green(), c.blue(), hasWp ? alphaOf(pct) : 255);
					};

					p.fillRect(railRect, (hasWp && !chatOnly) ? withA(st::sideBarBg->c, SurfaceTheme::folderRailGlassOpacityPercent()) : st::sideBarBg->c);
					p.fillRect(sideRect, (hasWp && !chatOnly) ? withA(st::dialogsBg->c, SurfaceTheme::sidebarGlassOpacityPercent()) : st::dialogsBg->c);
					p.fillRect(hdrRect, (hasWp && !chatOnly) ? withA(st::topBarBg->c, SurfaceTheme::headerGlassOpacityPercent()) : st::topBarBg->c);
					p.fillRect(pinRect, (hasWp && !chatOnly) ? withA(st::historyPinnedBg->c, SurfaceTheme::headerGlassOpacityPercent()) : st::historyPinnedBg->c);
					if (hasWp) {
						const int chatAlpha = std::clamp(SurfaceTheme::chatGlassOpacityPercent() * 255 / 140, 10, 175);
						const auto bg = st::windowBg->c;
						p.fillRect(chatRect, QColor(bg.red(), bg.green(), bg.blue(), chatAlpha));
					} else {
						p.fillRect(chatRect, st::windowBgOver);
					}

					// Subtle panel dividers
					p.fillRect(railW, 0, 1, bounds.height(), QColor(255, 255, 255, 18));
					p.fillRect(chatLeft, 0, 1, bounds.height(), QColor(255, 255, 255, 18));

					// Folder rail dots
					p.setPen(Qt::NoPen);
					for (int i = 0; i < 4; ++i) {
						p.setBrush(i == 0 ? st::windowBgActive->c : QColor(255, 255, 255, 42));
						p.drawRoundedRect(QRect((railW - 10) / 2, 12 + i * 24, 10, 10), 4, 4);
					}

					// Search bar & chat list rows
					p.setBrush(st::filterInputInactiveBg);
					p.drawRoundedRect(QRect(railW + 7, 7, sideW - 14, 15), 7, 7);
					p.setBrush(st::dialogsBgActive);
					p.drawRoundedRect(QRect(railW + 6, 30, sideW - 12, 26), 6, 6);
					for (int i = 0; i < 3; ++i) {
						p.setBrush(QColor(255, 255, 255, 20));
						p.drawRoundedRect(QRect(railW + 6, 62 + i * 30, sideW - 12, 24), 6, 6);
					}

					// Header title bar indicator & pinned accent
					p.setBrush(QColor(255, 255, 255, 45));
					p.drawRoundedRect(QRect(chatLeft + 10, 9, 68, 7), 3, 3);
					p.setBrush(st::windowBgActive);
					p.drawRoundedRect(QRect(chatLeft + 10, hdrH + 4, 2, 8), 1, 1);

					// Compact realistic message bubbles
					const int bTop = hdrH + pinH + 16;
					p.setBrush(st::msgInBg);
					p.drawRoundedRect(QRect(chatLeft + 12, bTop, std::min(138, chatW / 2), 22), 8, 8);
					p.setBrush(st::msgOutBg);
					p.drawRoundedRect(QRect(bounds.width() - std::min(126, chatW / 2) - 12, bTop + 30, std::min(126, chatW / 2), 22), 8, 8);
					p.setBrush(st::msgInBg);
					p.drawRoundedRect(QRect(chatLeft + 12, bTop + 60, std::min(96, chatW / 3), 22), 8, 8);

					// Composer preview reflecting FloatingPill vs DockedBar
					if (SurfaceTheme::composerStyle() == ComposerStyle::FloatingPill) {
						const QRect pill = compArea.adjusted(10, 4, -10, -6);
						p.setBrush(withA(st::historyComposeAreaBg->c, SurfaceTheme::composerGlassOpacityPercent()));
						p.setPen(QPen(QColor(255, 255, 255, 36), 1.0));
						p.drawRoundedRect(pill, 11, 11);
					} else {
						p.fillRect(compArea, withA(st::historyComposeAreaBg->c, SurfaceTheme::composerGlassOpacityPercent()));
						p.setPen(Qt::NoPen);
						p.setBrush(st::filterInputInactiveBg);
						p.drawRoundedRect(compArea.adjusted(10, 6, -10, -6), 8, 8);
					}

					// Resolution & framing badge when wallpaper is active
					if (hasWp) {
						const QSize res = WallpaperEngine::sourceResolution();
						QString badgeText = res.isValid()
							? QStringLiteral("%1×%2 · %3%").arg(res.width()).arg(res.height()).arg(WallpaperEngine::zoomPercent())
							: QStringLiteral("%1%").arg(WallpaperEngine::zoomPercent());
						QFont bf = st::normalFont->f;
						bf.setPixelSize(style::ConvertScale(10));
						p.setFont(bf);
						const int bw = QFontMetrics(bf).horizontalAdvance(badgeText) + 14;
						const QRect badgeRect(bounds.width() - bw - 8, 5, bw, 17);
						p.setPen(Qt::NoPen);
						p.setBrush(QColor(0, 0, 0, 145));
						p.drawRoundedRect(badgeRect, 8, 8);
						p.setPen(QColor(240, 244, 255));
						p.drawText(badgeRect, Qt::AlignCenter, badgeText);
					}

					// Highlight hovered role region
					const int hl = hoveredRole->current();
					QRect hlRect;
					if (hl == int(UiElementColorRole::FolderRailBg)) hlRect = railRect;
					else if (hl == int(UiElementColorRole::SidebarBg)) hlRect = sideRect;
					else if (hl == int(UiElementColorRole::SidebarActiveBg)) hlRect = QRect(railW + 6, 30, sideW - 12, 26);
					else if (hl == int(UiElementColorRole::HeaderBg)) hlRect = QRect(chatLeft, 0, chatW, hdrH + pinH);
					else if (hl == int(UiElementColorRole::ComposerBg)) hlRect = compArea.adjusted(4, 2, -4, -3);
					else if (hl == int(UiElementColorRole::IncomingBubbleBg)) hlRect = QRect(chatLeft + 12, bTop, std::min(138, chatW / 2), 22);
					else if (hl == int(UiElementColorRole::OutgoingBubbleBg)) hlRect = QRect(bounds.width() - std::min(126, chatW / 2) - 12, bTop + 30, std::min(126, chatW / 2), 22);
					if (!hlRect.isEmpty()) {
						p.setBrush(Qt::NoBrush);
						p.setPen(QPen(st::windowBgActive->c, 2.0));
						p.drawRoundedRect(hlRect.adjusted(1, 1, -1, -1), 6, 6);
					}

					p.setClipping(false);
					p.setPen(QPen(st::windowShadowFg->c, 1.0));
					p.setBrush(Qt::NoBrush);
					p.drawRoundedRect(
						QRectF(bounds).adjusted(0.5, 0.5, -0.5, -0.5),
						st::roundRadiusLarge,
						st::roundRadiusLarge);
				}, preview->lifetime());
			}

			// Curated Presets & Composer Style
			::Ui::AddSubsectionTitle(
				container,
				Spark::TrValue("Theme Presets", "Пресеты тем", "Design-Vorlagen"));

			{
				constexpr int kCardHeight = 52;
				constexpr int kGapX = 8;
				constexpr int kGapY = 8;
				constexpr int kRows = 3;
				constexpr int kGridHeight = kRows * kCardHeight + (kRows - 1) * kGapY;

				const auto grid = container->add(
					object_ptr<::Ui::RpWidget>(container),
					st::boxRowPadding + QMargins(0, 4, 0, 6));
				grid->setMinimumHeight(kGridHeight);
				grid->resize(st::boxWideWidth, kGridHeight);

				auto cards = std::make_shared<std::array<::Ui::AbstractButton*, 6>>();
				for (int i = 0; i < 6; ++i) {
					const auto &preset = kCuratedPresets[i];
					const auto card = ::Ui::CreateChild<::Ui::AbstractButton>(grid);
					card->setPointerCursor(true);
					(*cards)[i] = card;

					card->setClickedCallback([=, preset = preset] {
						std::array<std::optional<QColor>, SurfaceTheme::kRoleCount> batch;
						for (int r = 0; r < SurfaceTheme::kRoleCount; ++r) {
							batch[r] = RgbHexColor(preset.rgb[r]);
						}
						SurfaceTheme::applyPaletteBatch(batch, true);
						ShowStudioToast(
							controller,
							container.get(),
							Spark::Tr(
								"Applied preset: %1",
								"Применён пресет: %1",
								"Vorlage angewendet: %1")
								.arg(Spark::Tr(preset.en, preset.ru, preset.de)));
					});

					SurfaceTheme::changes() | rpl::on_next([=] {
						card->update();
					}, card->lifetime());

					card->paintRequest() | rpl::on_next([=, preset = preset](QRect) {
						Painter p(card);
						auto hq = PainterHighQualityEnabler(p);
						const auto bounds = card->rect();
						const bool active = IsPresetActive(preset);
						const bool over = card->isOver() || card->isDown();
						const QColor accent = RgbHexColor(preset.rgb[int(UiElementColorRole::AccentColor)]);
						QColor bg = st::windowBgOver->c;
						if (over) {
							bg = bg.lighter(110);
						}
						p.setPen(Qt::NoPen);
						p.setBrush(bg);
						p.drawRoundedRect(bounds, st::roundRadiusLarge, st::roundRadiusLarge);

						const QColor border = active
							? accent
							: (over ? st::windowActiveTextFg->c : st::windowShadowFg->c);
						p.setPen(QPen(border, active ? 1.75 : 1.0));
						p.setBrush(Qt::NoBrush);
						p.drawRoundedRect(
							QRectF(bounds).adjusted(0.75, 0.75, -0.75, -0.75),
							st::roundRadiusLarge,
							st::roundRadiusLarge);

						const QString titleText = Spark::Tr(preset.en, preset.ru, preset.de);
						p.setFont(active ? st::normalFont->bold() : st::normalFont);
						p.setPen(active ? st::windowActiveTextFg : st::windowFg);
						p.drawText(
							QRect(10, 6, bounds.width() - 20, 20),
							Qt::AlignLeft | Qt::AlignVCenter,
							st::normalFont->elided(titleText, bounds.width() - 20));

						const std::array<uint32_t, 4> dots = {
							preset.rgb[int(UiElementColorRole::FolderRailBg)],
							preset.rgb[int(UiElementColorRole::SidebarBg)],
							preset.rgb[int(UiElementColorRole::OutgoingBubbleBg)],
							preset.rgb[int(UiElementColorRole::AccentColor)],
						};
						int dx = 10;
						const int dy = bounds.height() - 21;
						for (const auto rgb : dots) {
							p.setPen(QPen(st::windowShadowFg->c, 0.8));
							p.setBrush(RgbHexColor(rgb));
							p.drawEllipse(QRect(dx, dy, 13, 13));
							dx += 18;
						}
					}, card->lifetime());
				}

				grid->widthValue() | rpl::on_next([=](int w) {
					const int colW = std::max(80, (w - kGapX) / 2);
					for (int i = 0; i < 6; ++i) {
						(*cards)[i]->setGeometry(
							(i % 2) * (colW + kGapX),
							(i / 2) * (kCardHeight + kGapY),
							colW,
							kCardHeight);
					}
				}, grid->lifetime());
			}

			// Accent Color (Telegram native colorizer + Spark AccentColor sync)
			{
				::Ui::AddSkip(container, st::boxLittleSkip);
				::Ui::AddSubsectionTitle(
					container,
					Spark::TrValue(
						"Accent Color",
						"Акцентный цвет",
						"Akzentfarbe"));

				static constexpr std::array<uint32_t, 9> kAccentSwatches = {
					0x5865F2u, // Spark Indigo
					0x38BDF8u, // Sky Blue
					0x22C55Eu, // Emerald
					0xA855F7u, // Violet
					0xEC4899u, // Pink
					0xEF4444u, // Crimson
					0xF97316u, // Amber
					0x14B8A6u, // Teal
					0x94A3B8u, // Slate
				};
				constexpr int kDotSize = 26;
				constexpr int kRowH = 34;
				const auto swatchRow = container->add(
					object_ptr<::Ui::RpWidget>(container),
					st::boxRowPadding + QMargins(0, 2, 0, 4));
				swatchRow->setMinimumHeight(kRowH);
				swatchRow->resize(st::boxWideWidth, kRowH);

				auto dotBtns = std::make_shared<std::vector<::Ui::AbstractButton*>>();
				dotBtns->reserve(kAccentSwatches.size() + 1);
				for (const uint32_t rgb : kAccentSwatches) {
					const QColor swatchColor = RgbHexColor(rgb);
					const auto dot = ::Ui::CreateChild<::Ui::AbstractButton>(swatchRow);
					dot->setPointerCursor(true);
					dotBtns->push_back(dot);
					dot->setClickedCallback([swatchColor] {
						SurfaceTheme::applyTelegramAccentColor(swatchColor);
					});
					SurfaceTheme::changes() | rpl::on_next([dot] {
						dot->update();
					}, dot->lifetime());
					dot->paintRequest() | rpl::on_next([=](QRect) {
						Painter p(dot);
						auto hq = PainterHighQualityEnabler(p);
						const auto cur = SurfaceTheme::currentTelegramAccentColor();
						const bool selected = (std::abs(cur.red() - swatchColor.red()) <= 6
							&& std::abs(cur.green() - swatchColor.green()) <= 6
							&& std::abs(cur.blue() - swatchColor.blue()) <= 6);
						const QRectF r = QRectF(dot->rect()).adjusted(2.0, 2.0, -2.0, -2.0);
						p.setPen(Qt::NoPen);
						p.setBrush(swatchColor);
						p.drawEllipse(r);
						if (selected) {
							p.setPen(QPen(QColor(255, 255, 255), 2.2));
							p.setBrush(Qt::NoBrush);
							p.drawEllipse(r.adjusted(2.5, 2.5, -2.5, -2.5));
						} else if (dot->isOver()) {
							p.setPen(QPen(QColor(255, 255, 255, 160), 1.4));
							p.setBrush(Qt::NoBrush);
							p.drawEllipse(r.adjusted(0.8, 0.8, -0.8, -0.8));
						}
					}, dot->lifetime());
				}

				// Custom rainbow accent color picker dot (opens native ColorEditor)
				const auto customDot = ::Ui::CreateChild<::Ui::AbstractButton>(swatchRow);
				customDot->setPointerCursor(true);
				dotBtns->push_back(customDot);
				customDot->setClickedCallback([=] {
					const QColor initial = SurfaceTheme::currentTelegramAccentColor();
					ShowStudioBox(
						controller,
						container.get(),
						Box([=](not_null<::Ui::GenericBox*> colorBox) {
							colorBox->setTitle(Spark::TrValue(
								"Accent Color",
								"Акцентный цвет",
								"Akzentfarbe"));
							const auto editor = colorBox->addRow(object_ptr<ColorEditor>(
								colorBox,
								ColorEditor::Mode::RGBA,
								initial));
							const auto apply = [=] {
								SurfaceTheme::applyTelegramAccentColor(editor->color());
								colorBox->closeBox();
							};
							editor->submitRequests() | rpl::on_next(apply, editor->lifetime());
							colorBox->addButton(
								Spark::TrValue("Apply", "Применить", "Anwenden"),
								apply);
							colorBox->addButton(
								Spark::TrValue("Cancel", "Отмена", "Abbrechen"),
								[=] { colorBox->closeBox(); });
						}));
				});
				customDot->paintRequest() | rpl::on_next([=](QRect) {
					Painter p(customDot);
					auto hq = PainterHighQualityEnabler(p);
					const auto b = QRectF(customDot->rect()).adjusted(2.0, 2.0, -2.0, -2.0);
					const auto c = b.center();
					const double rad = b.width() * 0.34;
					static constexpr std::array<uint32_t, 6> kRing = {
						0xEF4444u, 0xF59E0Bu, 0x22C55Eu, 0x38BDF8u, 0x6366F1u, 0xEC4899u
					};
					p.setPen(QPen(st::windowShadowFg->c, 1.0));
					p.setBrush(st::windowBgOver->c);
					p.drawEllipse(b);
					p.setPen(Qt::NoPen);
					for (int i = 0; i < 6; ++i) {
						const double ang = i * (3.14159265358979323846 / 3.0);
						p.setBrush(RgbHexColor(kRing[i]));
						p.drawEllipse(QPointF(c.x() + std::cos(ang) * rad, c.y() + std::sin(ang) * rad), 2.5, 2.5);
					}
					p.setBrush(QColor(255, 255, 255));
					p.drawEllipse(c, 2.2, 2.2);
				}, customDot->lifetime());

				swatchRow->widthValue() | rpl::on_next([=](int w) {
					const int n = int(dotBtns->size());
					const int gap = std::clamp((w - n * kDotSize) / std::max(1, n - 1), 6, 16);
					int x = 0;
					for (int i = 0; i < n; ++i) {
						(*dotBtns)[i]->setGeometry(x, (kRowH - kDotSize) / 2, kDotSize, kDotSize);
						x += kDotSize + gap;
					}
				}, swatchRow->lifetime());

				if (SurfaceTheme::systemAccentColorSupported()) {
					const auto sysBtn = ::Settings::AddButtonWithIcon(
						container,
						Spark::TrValue(
							"Use Windows system accent color",
							"Системный акцентный цвет Windows",
							"Windows-Systemakzentfarbe verwenden"),
						st::settingsButton,
						{ &st::menuIconPalette });
					sysBtn->toggleOn(
						rpl::single(SurfaceTheme::systemAccentColorEnabled())
						| rpl::then(SurfaceTheme::changes() | rpl::map([] {
							return SurfaceTheme::systemAccentColorEnabled();
						}))
					)->toggledChanges(
					) | rpl::on_next([](bool checked) {
						if (SurfaceTheme::systemAccentColorEnabled() != checked) {
							SurfaceTheme::setSystemAccentColorEnabled(checked);
						}
					}, sysBtn->lifetime());
				}
			}

			// Switchable Chat Composer Geometry (Floating Pill / Docked Bar)
			{
				const auto styleBtn = ::Settings::AddButtonWithLabel(
					container,
					Spark::TrValue(
						"Chat Composer Style",
						"Форма поля ввода в чате",
						"Eingabefeld-Stil"),
					rpl::single(SurfaceTheme::composerStyle())
					| rpl::then(SurfaceTheme::changes() | rpl::map([] {
						return SurfaceTheme::composerStyle();
					}))
					| rpl::map([](ComposerStyle s) {
						return (s == ComposerStyle::DockedBar)
							? Spark::Tr("Docked Glass Bar", "Пристыкованная панель", "Angedockte Leiste")
							: Spark::Tr("Floating Pill", "Парящая капсула", "Schwebende Kapsel");
					}),
					st::settingsButton,
					{ &st::menuIconCustomize });
				styleBtn->setClickedCallback([=] {
					const auto next = (SurfaceTheme::composerStyle() == ComposerStyle::FloatingPill)
						? ComposerStyle::DockedBar
						: ComposerStyle::FloatingPill;
					SurfaceTheme::setComposerStyle(next);
				});
			}

			// Auto-Palette from Wallpaper
			{
				const auto magicBtn = ::Settings::AddButtonWithIcon(
					container,
					Spark::TrValue(
						"Auto-Palette from Wallpaper",
						"Подобрать палитру из обоев",
						"Palette aus Hintergrund ableiten"),
					st::settingsButtonLight,
					{ &st::menuIconPalette });
				const auto syncMagic = [=] {
					const bool ready = WallpaperEngine::hasLoadedFrame();
					magicBtn->setDisabled(!ready);
					magicBtn->setPointerCursor(ready);
				};
				syncMagic();
				SurfaceTheme::changes() | rpl::on_next(syncMagic, magicBtn->lifetime());
				magicBtn->setClickedCallback([=] {
					const QImage frame = WallpaperEngine::currentSourceImage();
					const auto extracted = SurfaceTheme::extractMagicPalette(frame);
					if (!extracted) {
						ShowStudioToast(
							controller,
							container.get(),
							Spark::Tr(
								"Load a wallpaper image, GIF, or video first.",
								"Сначала загрузите обои (фото, GIF или видео).",
								"Laden Sie zuerst ein Hintergrundbild oder Video."));
						return;
					}
					SurfaceTheme::applyPaletteBatch(*extracted, true);
					ShowStudioToast(
						controller,
						container.get(),
						Spark::Tr(
							"Palette matched to current wallpaper.",
							"Палитра подобрана под текущие обои.",
							"Palette an den Hintergrund angepasst."));
				});
			}

			// Whole-App Wallpaper & 5 Glass Layers
			::Ui::AddSkip(container);
			::Ui::AddDivider(container);
			::Ui::AddSkip(container);
			::Ui::AddSubsectionTitle(
				container,
				Spark::TrValue(
					"Wallpaper & Glass Layers",
					"Обои и слои прозрачности",
					"Hintergrund & Glasebenen"));

			{
				const auto wpToggle = ::Settings::AddButtonWithIcon(
					container,
					Spark::TrValue(
						"Enable Whole-App Wallpaper",
						"Включить общие обои приложения",
						"App-weiten Hintergrund aktivieren"),
					st::settingsButton,
					{ &st::menuIconPalette });
				wpToggle->toggleOn(
					rpl::single(WallpaperEngine::enabled())
					| rpl::then(SurfaceTheme::changes() | rpl::map([] {
						return WallpaperEngine::enabled();
					}))
					| rpl::distinct_until_changed());
				wpToggle->toggledChanges() | rpl::filter([](bool v) {
					return v != WallpaperEngine::enabled();
				}) | rpl::on_next([=](bool v) {
					QString err;
					if (!WallpaperEngine::setEnabled(v, &err)) {
						ShowStudioToast(controller, container.get(), err);
						wpToggle->toggleOn(rpl::single(WallpaperEngine::enabled()));
					}
				}, wpToggle->lifetime());

				const auto pickBtn = ::Settings::AddButtonWithLabel(
					container,
					Spark::TrValue(
						"Choose Image, GIF or Video...",
						"Выбрать фото, GIF или видео...",
						"Bild, GIF oder Video wählen..."),
					rpl::single(WallpaperEngine::path())
					| rpl::then(SurfaceTheme::changes() | rpl::map([] {
						return WallpaperEngine::path();
					}))
					| rpl::map([](const QString &p) {
						return p.isEmpty()
							? Spark::Tr("None", "Нет", "Keine")
							: QFileInfo(p).fileName();
					}),
					st::settingsButton,
					{ &st::menuIconPhoto });
				pickBtn->setClickedCallback([=] {
					::FileDialog::GetOpenPath(
						QPointer<QWidget>(container.get()),
						Spark::Tr(
							"Choose Whole-App Wallpaper",
							"Выберите обои приложения",
							"App-Hintergrund wählen"),
						Spark::Tr(
							"Images, GIFs & Videos (*.png *.jpg *.jpeg *.webp *.bmp *.gif *.apng *.mp4 *.webm *.mkv);;All Files (*.*)",
							"Фото, GIF и видео (*.png *.jpg *.jpeg *.webp *.bmp *.gif *.apng *.mp4 *.webm *.mkv);;Все файлы (*.*)",
							"Bilder, GIFs & Videos (*.png *.jpg *.jpeg *.webp *.bmp *.gif *.apng *.mp4 *.webm *.mkv);;Alle Dateien (*.*)"),
						crl::guard(container.get(), [=](::FileDialog::OpenResult &&result) {
							if (result.paths.isEmpty() || result.paths.front().isEmpty()) {
								return;
							}
							QString err;
							if (!WallpaperEngine::setPathValidated(result.paths.front(), true, &err)) {
								ShowStudioToast(controller, container.get(), err);
							}
						}));
				});

				::Settings::AddButtonWithIcon(
					container,
					Spark::TrValue("Clear Wallpaper", "Очистить обои", "Hintergrund entfernen"),
					st::settingsButtonLight,
					{ &st::menuIconDelete }
				)->setClickedCallback([] {
					WallpaperEngine::clearWallpaper();
				});

				// Helper for one-click pill selector strips (Scope, Fit Mode, Aspect Ratio)
				const auto addPillRow = [&](
						rpl::producer<QString> title,
						std::vector<std::pair<QString, int>> items,
						Fn<int()> readVal,
						Fn<void(int)> writeVal) {
					container->add(
						object_ptr<::Ui::FlatLabel>(
							container,
							std::move(title),
							st::settingsExperimentalTitle),
						st::settingsExperimentalTitlePadding);

					const int count = int(items.size());
					const int cols = (count <= 3) ? count : ((count + 1) / 2);
					const int rows = (count + cols - 1) / cols;
					constexpr int kPillH = 30;
					constexpr int kGap = 6;
					const int gridH = rows * kPillH + (rows - 1) * kGap;

					const auto strip = container->add(
						object_ptr<::Ui::RpWidget>(container),
						st::boxRowPadding + QMargins(0, 2, 0, 6));
					strip->setMinimumHeight(gridH);
					strip->resize(st::boxWideWidth, gridH);

					auto btns = std::make_shared<std::vector<::Ui::AbstractButton*>>();
					btns->reserve(count);
					for (int idx = 0; idx < count; ++idx) {
						const auto [label, val] = items[idx];
						const auto btn = ::Ui::CreateChild<::Ui::AbstractButton>(strip);
						btn->setPointerCursor(true);
						btns->push_back(btn);
						btn->setClickedCallback([=] {
							writeVal(val);
						});
						rpl::merge(
							SurfaceTheme::changes(),
							WallpaperEngine::framesChanged()
						) | rpl::on_next([=] {
							btn->update();
						}, btn->lifetime());
						btn->paintRequest() | rpl::on_next([=](QRect) {
							Painter p(btn);
							auto hq = PainterHighQualityEnabler(p);
							const auto b = btn->rect();
							const bool active = (readVal() == val);
							const bool over = btn->isOver() || btn->isDown();
							const QColor fill = active
								? st::windowBgActive->c
								: (over ? st::windowBgOver->c.lighter(115) : st::windowBgOver->c);
							p.setPen(active
								? Qt::NoPen
								: QPen(st::windowShadowFg->c, 1.0));
							p.setBrush(fill);
							p.drawRoundedRect(QRectF(b).adjusted(0.5, 0.5, -0.5, -0.5), 8, 8);
							p.setFont(active ? st::normalFont->bold() : st::normalFont);
							p.setPen(active ? QColor(255, 255, 255) : st::windowFg->c);
							p.drawText(b.adjusted(6, 0, -6, 0), Qt::AlignCenter, st::normalFont->elided(label, std::max(20, b.width() - 12)));
						}, btn->lifetime());
					}

					strip->widthValue() | rpl::on_next([=](int w) {
						const int colW = std::max(56, (w - kGap * (cols - 1)) / cols);
						for (int idx = 0; idx < count; ++idx) {
							const int r = idx / cols;
							const int c = idx % cols;
							(*btns)[idx]->setGeometry(
								c * (colW + kGap),
								r * (kPillH + kGap),
								colW,
								kPillH);
						}
					}, strip->lifetime());
				};

				addPillRow(
					Spark::TrValue("Wallpaper Area", "Область обоев", "Hintergrundbereich"),
					{
						{ Spark::Tr("Whole Window", "Всё окно", "Ganzes Fenster"), int(WallpaperScope::WholeWindow) },
						{ Spark::Tr("Chat Area Only", "Только область чата", "Nur Chatbereich"), int(WallpaperScope::ChatOnly) },
					},
					[] { return int(WallpaperEngine::scope()); },
					[](int v) { WallpaperEngine::setScope(static_cast<WallpaperScope>(v)); });

				addPillRow(
					Spark::TrValue("Scaling & Sharpness", "Масштабирование и чёткость", "Skalierung & Schärfe"),
					{
						{ Spark::Tr("Smart Fit (Sharp)", "Под разрешение", "Smart (Scharf)"), int(WallpaperFitMode::AdaptiveSharp) },
						{ Spark::Tr("Fill Screen", "Заполнить", "Ausfüllen"), int(WallpaperFitMode::Cover) },
						{ Spark::Tr("Fit Whole", "Вписать целиком", "Einpassen"), int(WallpaperFitMode::Contain) },
						{ Spark::Tr("Original 1:1", "Оригинал 1:1", "Original 1:1"), int(WallpaperFitMode::NativePixel) },
						{ Spark::Tr("Stretch", "Растянуть", "Strecken"), int(WallpaperFitMode::Stretch) },
					},
					[] { return int(WallpaperEngine::fitMode()); },
					[](int v) { WallpaperEngine::setFitMode(static_cast<WallpaperFitMode>(v)); });

				addPillRow(
					Spark::TrValue("Frame Aspect Ratio", "Пропорции кадра", "Seitenverhältnis"),
					{
						{ Spark::Tr("Auto", "Авто", "Auto"), int(WallpaperAspectPreset::Auto) },
						{ QStringLiteral("16:9"), int(WallpaperAspectPreset::Ratio16x9) },
						{ QStringLiteral("16:10"), int(WallpaperAspectPreset::Ratio16x10) },
						{ QStringLiteral("4:3"), int(WallpaperAspectPreset::Ratio4x3) },
						{ QStringLiteral("1:1"), int(WallpaperAspectPreset::Ratio1x1) },
						{ QStringLiteral("9:16"), int(WallpaperAspectPreset::Ratio9x16) },
					},
					[] { return int(WallpaperEngine::aspectPreset()); },
					[](int v) { WallpaperEngine::setAspectPreset(static_cast<WallpaperAspectPreset>(v)); });

				const auto ambToggle = ::Settings::AddButtonWithIcon(
					container,
					Spark::TrValue(
						"Ambient Blur Margins (instead of black bars)",
						"Размытые края вместо чёрных полос",
						"Weichgezeichnete Ränder statt Balken"),
					st::settingsButton,
					{ &st::menuIconCustomize });
				ambToggle->toggleOn(
					rpl::single(WallpaperEngine::ambientMargins())
					| rpl::then(WallpaperEngine::framesChanged() | rpl::map([] {
						return WallpaperEngine::ambientMargins();
					}))
					| rpl::distinct_until_changed());
				ambToggle->toggledChanges() | rpl::filter([](bool v) {
					return v != WallpaperEngine::ambientMargins();
				}) | rpl::on_next([](bool v) {
					WallpaperEngine::setAmbientMargins(v);
				}, ambToggle->lifetime());
			}

			const auto addSlider = [&](
					not_null<::Ui::VerticalLayout*> target,
					rpl::producer<QString> titleProducer,
					int minVal,
					int maxVal,
					const QString &suffix,
					Fn<int()> read,
					Fn<void(int)> write) {
				target->add(
					object_ptr<::Ui::FlatLabel>(
						target,
						std::move(titleProducer),
						st::settingsExperimentalTitle),
					st::settingsExperimentalTitlePadding);
				auto swl = ::Settings::MakeSliderWithLabel(
					target,
					st::settingsScale,
					st::settingsScaleLabel,
					st::normalFont->spacew * 2,
					st::settingsScaleLabel.style.font->width(u"-100%"_q + suffix),
					true);
				target->add(std::move(swl.widget), st::settingsBigScalePadding);
				const auto slider = swl.slider;
				const auto label = swl.label;
				const int count = (maxVal - minVal) + 1;
				const int initial = std::clamp(read(), minVal, maxVal);
				const auto lastVal = std::make_shared<int>(initial);
				label->setText(u"%1%2"_q.arg(initial).arg(suffix));
				slider->setPseudoDiscrete(
					count,
					[minVal](int idx) { return minVal + idx; },
					initial,
					[=](int v) {
						*lastVal = v;
						label->setText(u"%1%2"_q.arg(v).arg(suffix));
						write(v);
					},
					[=](int v) {
						*lastVal = v;
						label->setText(u"%1%2"_q.arg(v).arg(suffix));
						write(v);
					});
				rpl::merge(
					SurfaceTheme::changes(),
					WallpaperEngine::framesChanged()
				) | rpl::on_next([=] {
					if (slider->isChanging()) {
						return;
					}
					const int cur = std::clamp(read(), minVal, maxVal);
					if (*lastVal != cur) {
						*lastVal = cur;
						label->setText(u"%1%2"_q.arg(cur).arg(suffix));
						slider->setValue((cur - minVal) / float64(count - 1));
					}
				}, slider->lifetime());
			};

			addSlider(container, Spark::TrValue("Wallpaper Zoom", "Масштаб обоев", "Zoom"), 50, 200, QStringLiteral("%"), [] { return WallpaperEngine::zoomPercent(); }, [](int v) { WallpaperEngine::setZoomPercent(v); });
			addSlider(container, Spark::TrValue("Horizontal Offset", "Смещение по горизонтали", "Horizontaler Versatz"), -100, 100, QStringLiteral("%"), [] { return WallpaperEngine::offsetXPercent(); }, [](int v) { WallpaperEngine::setOffsetXPercent(v); });
			addSlider(container, Spark::TrValue("Vertical Offset", "Смещение по вертикали", "Vertikaler Versatz"), -100, 100, QStringLiteral("%"), [] { return WallpaperEngine::offsetYPercent(); }, [](int v) { WallpaperEngine::setOffsetYPercent(v); });
			::Settings::AddButtonWithIcon(
				container,
				Spark::TrValue("Reset Wallpaper Framing", "Сбросить кадрирование обоев", "Ausschnitt zurücksetzen"),
				st::settingsButtonLight,
				{ &st::menuIconRestore }
			)->setClickedCallback([] {
				WallpaperEngine::resetFraming();
			});

			addSlider(container, Spark::TrValue("Wallpaper Dimming", "Затемнение обоев", "Abdunklung"), 0, 90, QStringLiteral("%"), [] { return WallpaperEngine::dimPercent(); }, [](int v) { WallpaperEngine::setDimPercent(v); });
			addSlider(container, Spark::TrValue("Backdrop Blur", "Размытие обоев", "Unschärfe"), 0, 30, QStringLiteral(" px"), [] { return WallpaperEngine::blurRadius(); }, [](int v) { WallpaperEngine::setBlurRadius(v); });
			addSlider(container, Spark::TrValue("Folder Rail Opacity", "Прозрачность панели папок", "Ordnerleiste Deckkraft"), 10, 98, QStringLiteral("%"), [] { return SurfaceTheme::folderRailGlassOpacityPercent(); }, [](int v) { SurfaceTheme::setFolderRailGlassOpacityPercent(v); });
			addSlider(container, Spark::TrValue("Sidebar & Search Opacity", "Прозрачность списка чатов", "Seitenleiste Deckkraft"), 10, 98, QStringLiteral("%"), [] { return SurfaceTheme::sidebarGlassOpacityPercent(); }, [](int v) { SurfaceTheme::setSidebarGlassOpacityPercent(v); });
			addSlider(container, Spark::TrValue("Header, Pinned & Title Opacity", "Прозрачность шапки и закрепа", "Kopfzeile Deckkraft"), 10, 98, QStringLiteral("%"), [] { return SurfaceTheme::headerGlassOpacityPercent(); }, [](int v) { SurfaceTheme::setHeaderGlassOpacityPercent(v); });
			addSlider(container, Spark::TrValue("Chat Canvas Opacity", "Прозрачность области чата", "Chatbereich Deckkraft"), 10, 98, QStringLiteral("%"), [] { return SurfaceTheme::chatGlassOpacityPercent(); }, [](int v) { SurfaceTheme::setChatGlassOpacityPercent(v); });
			addSlider(container, Spark::TrValue("Composer Opacity", "Прозрачность поля ввода", "Eingabefeld Deckkraft"), 10, 98, QStringLiteral("%"), [] { return SurfaceTheme::composerGlassOpacityPercent(); }, [](int v) { SurfaceTheme::setComposerGlassOpacityPercent(v); });

			// Advanced Per-Surface Colors (12 Semantic Roles in 4 Groups
			::Ui::AddSkip(container);
			::Ui::AddDivider(container);
			::Ui::AddSkip(container);

			const auto colorsToggle = ::Settings::AddButtonWithIcon(
				container,
				Spark::TrValue(
					"Enable Custom Surface Colors",
					"Включить пользовательские цвета",
					"Benutzerdefinierte Farben aktivieren"),
				st::settingsButton,
				{ &st::menuIconCustomize });
			colorsToggle->toggleOn(
				rpl::single(SurfaceTheme::customColorsEnabled())
				| rpl::then(SurfaceTheme::changes() | rpl::map([] {
					return SurfaceTheme::customColorsEnabled();
				}))
				| rpl::distinct_until_changed());
			colorsToggle->toggledChanges() | rpl::filter([](bool v) {
				return v != SurfaceTheme::customColorsEnabled();
			}) | rpl::on_next([](bool v) {
				SurfaceTheme::setCustomColorsEnabled(v);
			}, colorsToggle->lifetime());

			const auto advExpanded = box->lifetime().make_state<bool>(true);
			auto advInner = object_ptr<::Ui::VerticalLayout>(container);
			const auto advLayout = advInner.data();

			const auto addRoleGroup = [&](
					RoleGroup group,
					const char *en,
					const char *ru,
					const char *de) {
				::Ui::AddSkip(advLayout);
				::Ui::AddSubsectionTitle(advLayout, Spark::TrValue(en, ru, de));
				for (const auto &desc : kRoleDescriptors) {
					if (desc.group != group) {
						continue;
					}
					const auto btn = ::Settings::AddButtonWithIcon(
						advLayout,
						Spark::TrValue(desc.en, desc.ru, desc.de),
						st::settingsButton,
						{ &st::menuIconCustomize });
					const auto swatch = ::Ui::CreateChild<::Ui::RpWidget>(btn.get());
					swatch->setAttribute(Qt::WA_TransparentForMouseEvents);
					swatch->resize(132, 28);
					btn->sizeValue() | rpl::on_next([=](QSize sz) {
						swatch->move(
							sz.width() - swatch->width() - st::boxRowPadding.right(),
							(sz.height() - swatch->height()) / 2);
					}, swatch->lifetime());
					SurfaceTheme::changes() | rpl::on_next([=] {
						swatch->update();
					}, swatch->lifetime());

					const auto role = desc.role;
					btn->events() | rpl::on_next([=](not_null<QEvent*> ev) {
						if (ev->type() == QEvent::Enter) {
							*hoveredRole = int(role);
						} else if (ev->type() == QEvent::Leave && hoveredRole->current() == int(role)) {
							*hoveredRole = -1;
						}
					}, btn->lifetime());

					swatch->paintRequest() | rpl::on_next([=](QRect) {
						Painter p(swatch);
						auto hq = PainterHighQualityEnabler(p);
						const auto custom = SurfaceTheme::elementColor(role);
						const bool active = custom && custom->isValid();
						const QColor color = active ? *custom : SurfaceTheme::resolvedRoleColor(role);
						const QRect circleRect(swatch->width() - 20, (swatch->height() - 20) / 2, 20, 20);
						const QString hex = (color.alpha() < 255)
							? color.name(QColor::HexArgb).toUpper()
							: color.name(QColor::HexRgb).toUpper();
						p.setFont(st::normalFont);
						p.setPen(active ? st::windowActiveTextFg : st::windowSubTextFg);
						p.drawText(QRect(0, 0, circleRect.left() - 8, swatch->height()), Qt::AlignRight | Qt::AlignVCenter, hex);
						QPainterPath cp;
						cp.addEllipse(circleRect);
						p.save();
						p.setClipPath(cp);
						if (color.alpha() < 255) {
							PaintCheckerboard(p, circleRect, 5);
						}
						p.fillRect(circleRect, color);
						p.restore();
						p.setPen(QPen(active ? st::windowActiveTextFg->c : st::windowShadowFg->c, active ? 1.5 : 1.0));
						p.setBrush(Qt::NoBrush);
						p.drawEllipse(QRectF(circleRect).adjusted(0.5, 0.5, -0.5, -0.5));
					}, swatch->lifetime());

					btn->setClickedCallback([=, d = desc] {
						OpenRoleColorEditorBox(controller, container.get(), d);
					});
				}
			};

			addRoleGroup(RoleGroup::Navigation, "Navigation", "Навигация", "Navigation");
			addRoleGroup(RoleGroup::ChatComposer, "Chat & Composer", "Чат и поле ввода", "Chat & Eingabe");
			addRoleGroup(RoleGroup::PopupsMenus, "Popups & Menus", "Меню и всплывающие окна", "Menüs & Popups");
			addRoleGroup(RoleGroup::TextAccent, "Text & Accent", "Текст и акценты", "Text & Akzente");

			const auto advToggleBtn = ::Settings::AddButtonWithIcon(
				container,
				Spark::TrValue(
					"Advanced Per-Surface Colors (12 Roles)",
					"Расширенные цвета поверхностей (12 ролей)",
					"Erweiterte Oberflächenfarben (12 Rollen)"),
				st::settingsButtonLight,
				{ &st::menuIconPalette });
			const auto advWrap = container->add(
				object_ptr<::Ui::SlideWrap<::Ui::VerticalLayout>>(
					container,
					std::move(advInner)));
			advWrap->toggle(*advExpanded, anim::type::instant);
			advToggleBtn->setClickedCallback([=] {
				*advExpanded = !*advExpanded;
				advWrap->toggle(*advExpanded, anim::type::normal);
			});

			// Export & Import (.sparktheme.json v3
			::Ui::AddSkip(container);
			::Ui::AddDivider(container);
			::Ui::AddSkip(container);
			::Ui::AddSubsectionTitle(
				container,
				Spark::TrValue("Export & Import Theme", "Экспорт и импорт темы", "Design exportieren & importieren"));

			::Settings::AddButtonWithIcon(
				container,
				Spark::TrValue("Export Theme (.sparktheme.json)", "Экспорт темы (.sparktheme.json)", "Design exportieren (.sparktheme.json)"),
				st::settingsButtonLight,
				{ &st::menuIconExportTheme }
			)->setClickedCallback([=] {
				::FileDialog::GetWritePath(
					QPointer<QWidget>(box.get()),
					Spark::Tr("Export Spark Theme", "Экспорт темы Spark", "Spark-Design exportieren"),
					Spark::Tr("Spark Theme (*.sparktheme.json);;JSON (*.json);;", "Тема Spark (*.sparktheme.json);;JSON (*.json);;", "Spark-Design (*.sparktheme.json);;JSON (*.json);;") + ::FileDialog::AllFilesFilter(),
					filedialogDefaultName(u"spark_theme"_q, u".sparktheme.json"_q),
					crl::guard(box, [=](QString &&path) {
						if (path.isEmpty()) {
							return;
						}
						const auto jsonBytes = SurfaceTheme::exportThemeToJsonBytes();
						QSaveFile outFile(path);
						if (!outFile.open(QIODevice::WriteOnly | QIODevice::Truncate)
							|| outFile.write(jsonBytes) != jsonBytes.size()
							|| !outFile.commit()) {
							ShowStudioToast(controller, container.get(), Spark::Tr("Failed to export theme file.", "Не удалось сохранить файл темы.", "Designdatei konnte nicht exportiert werden."));
							return;
						}
						ShowStudioToast(controller, container.get(), Spark::Tr("Theme exported to %1.", "Тема экспортирована в %1.", "Design exportiert nach %1.").arg(QFileInfo(path).fileName()));
					}));
			});

			::Settings::AddButtonWithIcon(
				container,
				Spark::TrValue("Import Theme (.sparktheme.json)", "Импорт темы (.sparktheme.json)", "Design importieren (.sparktheme.json)"),
				st::settingsButton,
				{ &st::menuIconImportTheme }
			)->setClickedCallback([=] {
				::FileDialog::GetOpenPath(
					QPointer<QWidget>(box.get()),
					Spark::Tr("Import Spark Theme", "Импорт темы Spark", "Spark-Design importieren"),
					Spark::Tr("Spark Theme (*.sparktheme.json);;JSON (*.json);;", "Тема Spark (*.sparktheme.json);;JSON (*.json);;", "Spark-Design (*.sparktheme.json);;JSON (*.json);;") + ::FileDialog::AllFilesFilter(),
					crl::guard(box, [=](::FileDialog::OpenResult &&result) {
						QByteArray bytes = result.remoteContent;
						if (bytes.isEmpty() && !result.paths.isEmpty() && !result.paths.front().isEmpty()) {
							QFile inFile(result.paths.front());
							if (inFile.open(QIODevice::ReadOnly)) {
								bytes = inFile.readAll();
							}
						}
						if (bytes.isEmpty()) {
							ShowStudioToast(controller, container.get(), Spark::Tr("Could not read selected theme file.", "Не удалось прочитать файл темы.", "Ausgewählte Designdatei konnte nicht gelesen werden."));
							return;
						}
						QString note;
						[[maybe_unused]] const bool imported = SurfaceTheme::importThemeFromJsonBytes(bytes, &note);
						if (!note.isEmpty()) {
							ShowStudioToast(controller, container.get(), note);
						}
					}));
			});
		}));
}

} // namespace Spark::Ui
#endif // SPARK_DESKTOP_BUILD
