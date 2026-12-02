// Spark Desktop - Global Font Manager UI implementation.
#include "spark/ui/spark_font_manager_box.h"

#if defined(SPARK_DESKTOP_BUILD)

#include "spark/core/spark_asset_installer.h"
#include "spark/fonts/spark_font_catalog.h"
#include "spark/fonts/spark_font_manager.h"
#include "spark/spark_i18n.h"

#include "base/weak_ptr.h"
#include "boxes/abstract_box.h"
#include "core/application.h"
#include "core/core_settings.h"
#include "core/file_utilities.h"
#include "core/launcher.h"
#include "settings/settings_common.h"
#include "ui/layers/generic_box.h"
#include "ui/painter.h"
#include "ui/rp_widget.h"
#include "ui/vertical_list.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/checkbox.h"
#include "ui/widgets/fields/input_field.h"
#include "spark/ui/spark_ui_helpers.h"
#include "ui/widgets/labels.h"
#include "ui/wrap/slide_wrap.h"
#include "ui/wrap/vertical_layout.h"
#include "window/window_controller.h"
#include "window/window_session_controller.h"
#include "styles/style_boxes.h"
#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "styles/style_settings.h"
#include "styles/style_widgets.h"

#include <QtGui/QFont>
#include <QtGui/QFontDatabase>
#include <QtGui/QFontInfo>
#include <QtGui/QFontMetrics>
#include <QtGui/QPainter>

#include <crl/crl_on_main.h>
#include <rpl/rpl.h>

#include <algorithm>
#include <memory>
#include <vector>

namespace Spark::Ui {
namespace {

[[nodiscard]] bool HasExplicitWeightInName(const QString &name) {
	static const QStringList kTokens = {
		QStringLiteral("thin"),
		QStringLiteral("extralight"),
		QStringLiteral("light"),
		QStringLiteral("semilight"),
		QStringLiteral("medium"),
		QStringLiteral("semibold"),
		QStringLiteral("demibold"),
		QStringLiteral("bold"),
		QStringLiteral("extrabold"),
		QStringLiteral("black"),
		QStringLiteral("heavy"),
		QStringLiteral("condensed"),
	};
	const QString lower = name.toLower();
	for (const auto &tok : kTokens) {
		if (lower.contains(tok)) {
			return true;
		}
	}
	return false;
}

[[nodiscard]] QFont ResolvePreviewFont(
		const QString &requested,
		int pixelSize,
		bool wantBold,
		bool monospace) {
	const QString trimmed = requested.trimmed();
	if (trimmed.isEmpty()) {
		QFont base = monospace
			? QFontDatabase::systemFont(QFontDatabase::FixedFont)
			: st::normalFont->f;
		base.setPixelSize(pixelSize);
		if (!monospace && wantBold) {
			base.setWeight(QFont::DemiBold);
		}
		return base;
	}

	const auto allFamilies = QFontDatabase::families();
	QString exactFamily;
	for (const auto &fam : allFamilies) {
		if (fam.compare(trimmed, Qt::CaseInsensitive) == 0) {
			exactFamily = fam;
			break;
		}
	}

	QFont resolved;
	bool matchedViaDb = false;

	if (!exactFamily.isEmpty()) {
		const auto styles = QFontDatabase::styles(exactFamily);
		QString chosenStyle;
		if (!styles.isEmpty()) {
			if (wantBold && !HasExplicitWeightInName(exactFamily)) {
				for (const auto &st : styles) {
					if (st.contains(QStringLiteral("SemiBold"), Qt::CaseInsensitive)
						|| st.contains(QStringLiteral("DemiBold"), Qt::CaseInsensitive)
						|| st.compare(QStringLiteral("Bold"), Qt::CaseInsensitive) == 0) {
						chosenStyle = st;
						break;
					}
				}
			}
			if (chosenStyle.isEmpty()) {
				for (const auto &st : styles) {
					if (st.compare(QStringLiteral("Regular"), Qt::CaseInsensitive) == 0
						|| st.compare(QStringLiteral("Normal"), Qt::CaseInsensitive) == 0) {
						chosenStyle = st;
						break;
					}
				}
			}
			if (chosenStyle.isEmpty()) {
				chosenStyle = styles.front();
			}
		}
		resolved = QFontDatabase::font(exactFamily, chosenStyle, 12);
		matchedViaDb = true;
	} else {
		// Handle Windows DirectWrite sub-family names like "Bahnschrift SemiBold" or "Segoe UI Light".
		QStringList parts = trimmed.split(QLatin1Char(' '), Qt::SkipEmptyParts);
		for (int split = parts.size() - 1; split >= 1 && !matchedViaDb; --split) {
			const QString candFamily = parts.mid(0, split).join(QLatin1Char(' '));
			const QString candStyle = parts.mid(split).join(QLatin1Char(' '));
			for (const auto &fam : allFamilies) {
				if (fam.compare(candFamily, Qt::CaseInsensitive) == 0) {
					const auto styles = QFontDatabase::styles(fam);
					QString bestStyle;
					const QString compactTarget = candStyle.simplified().remove(QLatin1Char(' '));
					for (const auto &st : styles) {
						QString compactSt = st.simplified().remove(QLatin1Char(' '));
						if (compactSt.compare(compactTarget, Qt::CaseInsensitive) == 0
							|| compactSt.contains(compactTarget, Qt::CaseInsensitive)) {
							bestStyle = st;
							break;
						}
					}
					resolved = QFontDatabase::font(
						fam,
						bestStyle.isEmpty() ? candStyle : bestStyle,
						12);
					matchedViaDb = true;
					break;
				}
			}
		}
	}

	if (!matchedViaDb) {
		resolved = QFont(trimmed);
		if (wantBold && !HasExplicitWeightInName(trimmed)) {
			resolved.setWeight(QFont::DemiBold);
		}
	}

	resolved.setStyleStrategy(QFont::StyleStrategy(
		QFont::PreferMatch | QFont::PreferAntialias));
	if (monospace) {
		resolved.setStyleHint(QFont::Monospace);
	}
	resolved.setPixelSize(pixelSize);
	return resolved;
}

void ShowFontBox(
		Window::SessionController *controller,
		QWidget *fallbackParent,
		object_ptr<::Ui::BoxContent> box) {
	if (controller) {
		controller->show(std::move(box), ::Ui::LayerOption::KeepOther);
		return;
	}
	if (fallbackParent && Core::IsAppLaunched()) {
		if (const auto w = Core::App().findWindow(fallbackParent)) {
			w->show(std::move(box), ::Ui::LayerOption::KeepOther);
			return;
		}
	}
	::Ui::show(std::move(box), ::Ui::LayerOption::KeepOther);
}

class FontLivePreviewWidget final : public ::Ui::RpWidget {
public:
	explicit FontLivePreviewWidget(QWidget *parent)
	: ::Ui::RpWidget(parent) {
		setMinimumHeight(style::ConvertScale(156));
		resize(width(), style::ConvertScale(156));
	}

	void setActiveFonts(const QString &uiFamily, const QString &monoFamily) {
		_activeUiFamily = uiFamily;
		_activeMonoFamily = monoFamily;
		update();
	}

	void setHoverPreview(const QString &family, FontRoleKind role) {
		_hoverFamily = family;
		_hoverRole = role;
		_hoverActive = true;
		update();
	}

	void clearHoverPreview() {
		if (!_hoverActive) {
			return;
		}
		_hoverActive = false;
		_hoverFamily.clear();
		update();
	}

protected:
	void paintEvent(QPaintEvent *) override {
		QPainter p(this);
		PainterHighQualityEnabler hq(p);

		const auto r = rect().adjusted(
			style::ConvertScale(16),
			style::ConvertScale(6),
			-style::ConvertScale(16),
			-style::ConvertScale(6));
		p.setPen(QPen(st::shadowFg->c, 1.0));
		p.setBrush(st::windowBgOver->c);
		p.drawRoundedRect(r, style::ConvertScale(10), style::ConvertScale(10));

		const QString shownUi = (_hoverActive && _hoverRole == FontRoleKind::Ui)
			? _hoverFamily
			: _activeUiFamily;
		const QString shownMono = (_hoverActive && _hoverRole == FontRoleKind::Monospace)
			? _hoverFamily
			: _activeMonoFamily;

		const int padX = style::ConvertScale(14);
		int y = r.top() + style::ConvertScale(11);
		const int innerW = std::max(40, r.width() - padX * 2);

		QFont uiHead = ResolvePreviewFont(shownUi, style::ConvertScale(15), true, false);
		const QString resolvedUiName = QFontInfo(uiHead).family();
		const QString uiDisplayName = shownUi.isEmpty()
			? Spark::Tr("System (%1)", "По умолчанию (%1)", "Standard (%1)").arg(resolvedUiName)
			: shownUi;

		// Status badge on top-right ("Preview" while hovering, "Active" otherwise)
		const QString badgeTxt = _hoverActive
			? Spark::Tr("Preview", "Предпросмотр", "Vorschau")
			: Spark::Tr("Active", "Активен", "Aktiv");
		QFont badgeFont = st::normalFont->f;
		badgeFont.setPixelSize(style::ConvertScale(10));
		const int badgeW = QFontMetrics(badgeFont).horizontalAdvance(badgeTxt) + style::ConvertScale(14);
		const QRect badgeRect(
			r.right() - padX - badgeW,
			y + style::ConvertScale(1),
			badgeW,
			style::ConvertScale(18));
		p.setPen(Qt::NoPen);
		p.setBrush(_hoverActive ? st::windowBgActive->c : QColor(255, 255, 255, 22));
		p.drawRoundedRect(badgeRect, style::ConvertScale(9), style::ConvertScale(9));
		p.setFont(badgeFont);
		p.setPen(_hoverActive ? QColor(255, 255, 255) : st::windowSubTextFg->c);
		p.drawText(badgeRect, Qt::AlignCenter, badgeTxt);

		const int titleW = std::max(40, innerW - badgeW - style::ConvertScale(8));
		p.setFont(uiHead);
		p.setPen(st::windowFg->c);
		const QString uiTitle = Spark::Tr("UI: %1", "Интерфейс: %1", "UI: %1").arg(uiDisplayName);
		p.drawText(
			QRect(r.left() + padX, y, titleW, style::ConvertScale(22)),
			Qt::AlignLeft | Qt::AlignVCenter,
			QFontMetrics(uiHead).elidedText(uiTitle, Qt::ElideRight, titleW));
		y += style::ConvertScale(25);

		QFont uiBody = ResolvePreviewFont(shownUi, style::ConvertScale(13), false, false);
		p.setFont(uiBody);
		p.setPen(st::windowSubTextFg->c);
		const QString sampleUi = QStringLiteral(
			"Съешь же ещё этих мягких булок · Quick brown fox 0123456789");
		p.drawText(
			QRect(r.left() + padX, y, innerW, style::ConvertScale(22)),
			Qt::AlignLeft | Qt::AlignVCenter,
			QFontMetrics(uiBody).elidedText(sampleUi, Qt::ElideRight, innerW));
		y += style::ConvertScale(28);

		// Monospace code block preview with visible font label
		const QRect codeRect(
			r.left() + padX,
			y,
			innerW,
			std::max(style::ConvertScale(54), r.bottom() - y - style::ConvertScale(10)));
		p.setPen(Qt::NoPen);
		p.setBrush(st::windowBg->c);
		p.drawRoundedRect(codeRect, style::ConvertScale(8), style::ConvertScale(8));

		QFont mono = ResolvePreviewFont(shownMono, style::ConvertScale(12), false, true);
		const QString resolvedMonoName = QFontInfo(mono).family();
		const QString monoDisplayName = shownMono.isEmpty()
			? Spark::Tr("Default (%1)", "По умолчанию (%1)", "Standard (%1)").arg(resolvedMonoName)
			: shownMono;

		QFont monoLabelFont = st::normalFont->f;
		monoLabelFont.setPixelSize(style::ConvertScale(10));
		p.setFont(monoLabelFont);
		p.setPen(st::windowSubTextFg->c);
		p.drawText(
			QRect(codeRect.left() + style::ConvertScale(10), codeRect.top() + style::ConvertScale(5), codeRect.width() - style::ConvertScale(20), style::ConvertScale(16)),
			Qt::AlignLeft | Qt::AlignVCenter,
			Spark::Tr("Code: %1", "Код: %1", "Code: %1").arg(monoDisplayName));

		p.setFont(mono);
		p.setPen(st::windowFg->c);
		const QString monoCaption = QStringLiteral(
			"const auto ok = (x != 0); // Привет, мир!");
		p.drawText(
			QRect(codeRect.left() + style::ConvertScale(10), codeRect.top() + style::ConvertScale(24), codeRect.width() - style::ConvertScale(20), codeRect.height() - style::ConvertScale(28)),
			Qt::AlignLeft | Qt::AlignVCenter,
			QFontMetrics(mono).elidedText(
				monoCaption,
				Qt::ElideRight,
				std::max(20, codeRect.width() - style::ConvertScale(20))));
	}

private:
	QString _activeUiFamily;
	QString _activeMonoFamily;
	QString _hoverFamily;
	FontRoleKind _hoverRole = FontRoleKind::Ui;
	bool _hoverActive = false;
};

} // namespace

void ShowFontManagerBox(
		Window::SessionController *controller,
		QWidget *fallbackParent) {
	auto box = Box([=](not_null<::Ui::GenericBox*> box) {
		box->setWidth(style::ConvertScale(480));
		box->setTitle(Spark::TrValue(
			"Font Manager",
			"Менеджер шрифтов",
			"Schriftarten-Manager"));

		struct State {
			FontRoleKind activeRole = FontRoleKind::Ui;
			bool cyrillicOnly = true;
			QString searchText;
			QString previewUi = FontManager::uiFontFamily();
			QString previewMono = FontManager::monoFontFamily();
			FontLivePreviewWidget *previewWidget = nullptr;
			::Ui::SlideWrap<::Ui::VerticalLayout> *restartBannerWrap = nullptr;
			::Ui::VerticalLayout *catalogList = nullptr;
			::Ui::VerticalLayout *systemList = nullptr;
			rpl::variable<QString> roleHint;
		};
		const auto state = box->lifetime().make_state<State>();
		const auto layout = box->verticalLayout();

		// Pinned live preview card stays visible while scrolling through fonts
		state->previewWidget = box->setPinnedToTopContent(
			object_ptr<FontLivePreviewWidget>(box));
		state->previewWidget->setActiveFonts(state->previewUi, state->previewMono);

		// Restart-required banner (visible only after UI/Mono font changed)
		auto restartInner = object_ptr<::Ui::VerticalLayout>(layout);
		const auto restartBtn = ::Settings::AddButtonWithIcon(
			restartInner.data(),
			Spark::TrValue(
				"Font saved — click to Restart Spark Now",
				"Шрифт сохранён — нажмите для перезапуска Spark",
				"Schrift gespeichert — jetzt Spark neu starten"),
			st::settingsButton,
			{ &st::menuIconRestore });
		restartBtn->setClickedCallback([] {
			Core::Restart();
		});
		state->restartBannerWrap = layout->add(
			object_ptr<::Ui::SlideWrap<::Ui::VerticalLayout>>(
				layout,
				std::move(restartInner)));
		state->restartBannerWrap->toggle(
			FontManager::restartPending(),
			anim::type::instant);

		::Ui::AddSkip(layout, st::boxLittleSkip);

		// Target Role switch + Import + Reset
		const auto roleGroup = std::make_shared<::Ui::RadioenumGroup<FontRoleKind>>(
			FontRoleKind::Ui);
		box->addRow(
			object_ptr<::Ui::Radioenum<FontRoleKind>>(
				box,
				roleGroup,
				FontRoleKind::Ui,
				Spark::Tr(
					"Interface Font (UI & chat text)",
					"Шрифт интерфейса и сообщений",
					"Oberflächenschrift (UI & Chats)"),
				st::defaultCheckbox),
			st::boxRowPadding);
		box->addRow(
			object_ptr<::Ui::Radioenum<FontRoleKind>>(
				box,
				roleGroup,
				FontRoleKind::Monospace,
				Spark::Tr(
					"Monospace Font (code blocks)",
					"Моноширинный шрифт (блоки кода)",
					"Monospace-Schrift (Codeblöcke)"),
				st::defaultCheckbox),
			st::boxRowPadding);

		const auto cyrillicCheck = box->addRow(
			object_ptr<::Ui::Checkbox>(
				box,
				Spark::Tr(
					"Only show fonts with Cyrillic support",
					"Только шрифты с поддержкой кириллицы",
					"Nur Schriften mit Kyrillisch anzeigen"),
				state->cyrillicOnly,
				st::defaultCheckbox),
			st::boxRowPadding);

		::Ui::AddSkip(layout, st::boxLittleSkip);

		const auto searchField = box->addRow(
			object_ptr<::Ui::InputField>(
				box,
				Spark::Ui::RoundedInputFieldStyle(),
				::Ui::InputField::Mode::SingleLine,
				Spark::TrValue(
					"Filter fonts by name...",
					"Поиск шрифта по названию...",
					"Schriftarten nach Namen filtern..."),
				QString()),
			st::boxRowPadding);

		::Ui::AddSkip(layout, st::boxLittleSkip);

		// Quick actions: Import local .ttf/.otf and Reset to Default
		const auto importBtn = ::Settings::AddButtonWithIcon(
			layout,
			Spark::TrValue(
				"Import Local .ttf / .otf Font File...",
				"Импортировать локальный .ttf / .otf шрифт...",
				"Lokale .ttf / .otf Schriftdatei importieren..."),
			st::settingsButton,
			{ &st::menuIconFile });
		const auto resetBtn = ::Settings::AddButtonWithIcon(
			layout,
			Spark::TrValue(
				"Reset UI & Monospace Fonts to System Default",
				"Сбросить оба шрифта к системным по умолчанию",
				"UI- & Monospace-Schriften auf Standard zurücksetzen"),
			st::settingsButtonLight,
			{ &st::menuIconRestore });

		::Ui::AddSkip(layout);
		::Ui::AddDivider(layout);
		::Ui::AddSkip(layout);
		::Ui::AddSubsectionTitle(
			layout,
			Spark::TrValue(
				"Curated Static Cyrillic Font Catalog (On-Demand)",
				"Каталог шрифтов с кириллицей (установка по клику)",
				"Kuratierter Kyrillisch-Schriftkatalog (Auf Abruf)"));

		state->catalogList = layout->add(object_ptr<::Ui::VerticalLayout>(layout));

		::Ui::AddSkip(layout);
		::Ui::AddDivider(layout);
		::Ui::AddSkip(layout);
		::Ui::AddSubsectionTitle(
			layout,
			Spark::TrValue(
				"Installed System & Imported Fonts",
				"Установленные системные и импортированные шрифты",
				"Installierte System- & importierte Schriften"));

		state->systemList = layout->add(object_ptr<::Ui::VerticalLayout>(layout));

		const auto applyFamily = [boxWeak = base::make_weak(box.get()), state](
				const QString &family,
				FontRoleKind role) {
			if (role == FontRoleKind::Ui) {
				FontManager::setUiFontFamily(family);
				state->previewUi = family;
			} else {
				FontManager::setMonoFontFamily(family);
				state->previewMono = family;
			}
			if (state->previewWidget) {
				state->previewWidget->clearHoverPreview();
				state->previewWidget->setActiveFonts(state->previewUi, state->previewMono);
			}
			if (state->restartBannerWrap) {
				state->restartBannerWrap->toggle(
					FontManager::restartPending(),
					anim::type::instant);
			}
			if (const auto b = boxWeak.get()) {
				b->showToast(Spark::Tr(
					"Applied %1 font: %2 (restart Spark to refresh all cached text).",
					"Применён %1 шрифт: %2 (перезапустите Spark для полного обновления).",
					"%1-Schrift angewendet: %2 (Spark neu starten für vollständige Aktualisierung).")
					.arg(role == FontRoleKind::Ui
						? Spark::Tr("UI", "UI", "UI")
						: Spark::Tr("Monospace", "моноширинный", "Monospace"))
					.arg(family.isEmpty()
						? Spark::Tr("System Default", "Системный", "Systemstandard")
						: family));
			}
		};

		const auto rebuildLists = std::make_shared<Fn<void()>>();
		*rebuildLists = [boxWeak = base::make_weak(box.get()), layout, state, applyFamily, rebuildLists] {
			const auto clearContainer = [](::Ui::VerticalLayout *c) {
				while (c && c->count() > 0) {
					delete c->widgetAt(0);
				}
			};
			clearContainer(state->catalogList);
			clearContainer(state->systemList);

			const auto needle = state->searchText.trimmed().toLower();
			const auto activeCurrent = (state->activeRole == FontRoleKind::Ui)
				? FontManager::uiFontFamily()
				: FontManager::monoFontFamily();

			// 1. Curated downloadable static Cyrillic catalog
			int catalogShown = 0;
			for (const auto &entry : FontCatalog::entries()) {
				if (entry.role != state->activeRole) {
					continue;
				}
				if (!needle.isEmpty()
					&& !entry.displayName.toLower().contains(needle)
					&& !entry.license.toLower().contains(needle)) {
					continue;
				}
				++catalogShown;
				const bool installed = FontCatalog::isInstalled(entry);
				const bool isSelected = installed
					&& (activeCurrent.compare(entry.qtFamilyName, Qt::CaseInsensitive) == 0);
				const auto transferId = FontCatalog::transferIdFor(entry.id);
				const auto transfer = AssetInstaller::instance().state(transferId);
				const bool activeTransfer = transfer.has_value()
					&& (transfer->status == AssetTransferStatus::Queued
						|| transfer->status == AssetTransferStatus::Downloading
						|| transfer->status == AssetTransferStatus::Verifying);

				const double kb = static_cast<double>(entry.totalBytes()) / 1024.0;
				const auto sizeStr = (kb >= 1024.0)
					? QStringLiteral("%1 MB").arg(QString::number(kb / 1024.0, 'f', 2))
					: QStringLiteral("%1 KB").arg(QString::number(kb, 'f', 0));

				QString rightLabel;
				if (activeTransfer) {
					if (transfer->status == AssetTransferStatus::Verifying) {
						rightLabel = Spark::Tr("Verifying SHA-256...", "Проверка SHA-256...", "Prüfe SHA-256...");
					} else if (transfer->bytesTotal > 0) {
						const int pct = static_cast<int>(
							(transfer->bytesReceived * 100LL) / transfer->bytesTotal);
						rightLabel = Spark::Tr("Downloading %1%", "Загрузка %1%", "Lädt %1%").arg(pct);
					} else {
						rightLabel = Spark::Tr("Queued...", "В очереди...", "Warteschlange...");
					}
				} else if (isSelected) {
					rightLabel = Spark::Tr("Active ✓", "Активен ✓", "Aktiv ✓");
				} else if (installed) {
					rightLabel = Spark::Tr("Installed · Apply", "Установлен · Применить", "Installiert · Anwenden");
				} else {
					rightLabel = Spark::Tr("Download · %1", "Скачать · %1", "Laden · %1").arg(sizeStr);
				}

				const auto btn = ::Settings::AddButtonWithLabel(
					state->catalogList,
					rpl::single(entry.displayName),
					rpl::single(rightLabel),
					st::settingsButton,
					{
						activeTransfer
							? &st::menuIconCancel
							: installed
							? &st::menuIconMarkRead
							: &st::menuIconDownload,
					});

				const auto desc = Spark::Tr(
					entry.descriptionEn.toUtf8().constData(),
					entry.descriptionRu.toUtf8().constData(),
					entry.descriptionDe.toUtf8().constData());
				const auto sub = state->catalogList->add(
					object_ptr<::Ui::FlatLabel>(
						state->catalogList,
						QStringLiteral("%1 · %2").arg(entry.license, desc),
						st::boxDividerLabel),
					st::boxRowPadding);
				sub->setTextColorOverride(st::windowSubTextFg->c);

				btn->events() | rpl::on_next([state, entry, installed](not_null<QEvent*> ev) {
					if (!state->previewWidget || !installed) {
						return;
					}
					if (ev->type() == QEvent::Enter) {
						[[maybe_unused]] const auto reg = FontManager::registerFontDirectory(
							FontCatalog::installDirFor(entry));
						state->previewWidget->setHoverPreview(entry.qtFamilyName, entry.role);
					} else if (ev->type() == QEvent::Leave) {
						state->previewWidget->clearHoverPreview();
					}
				}, btn->lifetime());

				btn->setClickedCallback([boxWeak, state, entry, installed, activeTransfer, transferId, applyFamily, rebuildLists] {
					if (activeTransfer) {
						AssetInstaller::instance().cancel(transferId);
						(*rebuildLists)();
						return;
					}
					if (installed) {
						[[maybe_unused]] const auto reg = FontManager::registerFontDirectory(
							FontCatalog::installDirFor(entry));
						applyFamily(entry.qtFamilyName, entry.role);
						(*rebuildLists)();
						return;
					}
					QString err;
					if (!FontCatalog::enqueueInstall(entry, &err)) {
						if (const auto b = boxWeak.get()) {
							b->showToast(err);
						}
					}
					(*rebuildLists)();
				});

				if (installed && !activeTransfer) {
					const auto delBtn = ::Settings::AddButtonWithIcon(
						state->catalogList,
						Spark::TrValue(
							"Delete Downloaded Font Family",
							"Удалить скачанный шрифт",
							"Heruntergeladene Schrift löschen"),
						st::settingsButtonLight,
						{ &st::menuIconDelete });
					delBtn->setClickedCallback([boxWeak, entry, rebuildLists] {
						QString err;
						const bool removed = FontCatalog::removeInstalled(entry, &err);
						if (const auto b = boxWeak.get()) {
							b->showToast(removed
								? Spark::Tr("Removed %1.", "Шрифт %1 удалён.", "%1 entfernt.").arg(entry.displayName)
								: err);
						}
						(*rebuildLists)();
					});
				}
			}
			if (catalogShown == 0) {
				state->catalogList->add(
					object_ptr<::Ui::FlatLabel>(
						state->catalogList,
						Spark::TrValue(
							"No catalog fonts match your filter.",
							"В каталоге нет шрифтов по этому запросу.",
							"Keine Katalog-Schriften gefunden."),
						st::boxDividerLabel),
					st::boxRowPadding);
			}

			// 2. Installed System & Imported fonts
			const auto families = FontManager::listSystemFamilies(
				state->cyrillicOnly,
				state->activeRole == FontRoleKind::Monospace);
			int sysShown = 0;
			constexpr int kMaxSystemRows = 60;
			for (const auto &fam : families) {
				if (!needle.isEmpty() && !fam.toLower().contains(needle)) {
					continue;
				}
				if (sysShown >= kMaxSystemRows) {
					break;
				}
				++sysShown;
				const bool isSelected =
					(activeCurrent.compare(fam, Qt::CaseInsensitive) == 0);
				const auto btn = ::Settings::AddButtonWithLabel(
					state->systemList,
					rpl::single(fam),
					rpl::single(isSelected
						? Spark::Tr("Active ✓", "Активен ✓", "Aktiv ✓")
						: Spark::Tr("Use", "Выбрать", "Nutzen")),
					st::settingsButtonNoIcon);
				// Render a live specimen ("Aa Бб") directly in this row's own typeface
				const bool rowIsMono = (state->activeRole == FontRoleKind::Monospace);
				const auto sample = ::Ui::CreateChild<::Ui::RpWidget>(btn.get());
				sample->setAttribute(Qt::WA_TransparentForMouseEvents);
				sample->resize(style::ConvertScale(64), style::ConvertScale(26));
				btn->sizeValue() | rpl::on_next([sample](QSize sz) {
					sample->move(
						std::max(0, sz.width() - style::ConvertScale(148)),
						(sz.height() - sample->height()) / 2);
				}, sample->lifetime());
				sample->paintRequest() | rpl::on_next([sample, fam, rowIsMono](QRect) {
					QPainter p(sample);
					PainterHighQualityEnabler hq(p);
					p.setFont(ResolvePreviewFont(fam, style::ConvertScale(13), false, rowIsMono));
					p.setPen(st::windowSubTextFg->c);
					p.drawText(sample->rect(), Qt::AlignRight | Qt::AlignVCenter, QStringLiteral("Aa Бб"));
				}, sample->lifetime());
				btn->events() | rpl::on_next([state, fam](not_null<QEvent*> ev) {
					if (!state->previewWidget) {
						return;
					}
					if (ev->type() == QEvent::Enter) {
						state->previewWidget->setHoverPreview(fam, state->activeRole);
					} else if (ev->type() == QEvent::Leave) {
						state->previewWidget->clearHoverPreview();
					}
				}, btn->lifetime());
				btn->setClickedCallback([state, fam, applyFamily, rebuildLists] {
					applyFamily(fam, state->activeRole);
					(*rebuildLists)();
				});
			}
			if (sysShown == 0) {
				state->systemList->add(
					object_ptr<::Ui::FlatLabel>(
						state->systemList,
						Spark::TrValue(
							"No installed system fonts match your filter.",
							"Нет установленных шрифтов по этому фильтру.",
							"Keine installierten Systemschriften gefunden."),
						st::boxDividerLabel),
					st::boxRowPadding);
			}

			if (const auto b = boxWeak.get(); b && b->width() > 0) {
				layout->resizeToWidth(b->width());
			}
		};

		roleGroup->setChangedCallback([state, rebuildLists](FontRoleKind next) {
			state->activeRole = next;
			(*rebuildLists)();
		});
		cyrillicCheck->checkedChanges(
		) | rpl::on_next([state, rebuildLists](bool checked) {
			state->cyrillicOnly = checked;
			(*rebuildLists)();
		}, box->lifetime());
		searchField->changes(
		) | rpl::on_next([state, searchField, rebuildLists] {
			state->searchText = searchField->getLastText();
			(*rebuildLists)();
		}, searchField->lifetime());

		importBtn->setClickedCallback([boxWeak = base::make_weak(box.get()), state, applyFamily, rebuildLists] {
			::FileDialog::GetOpenPath(
				Core::App().getFileDialogParent(),
				Spark::Tr(
					"Import Static Font File (.ttf / .otf)",
					"Импорт файла шрифта (.ttf / .otf)",
					"Schriftdatei importieren (.ttf / .otf)"),
				Spark::Tr(
					"Font Files (*.ttf *.otf);;",
					"Файлы шрифтов (*.ttf *.otf);;",
					"Schriftdateien (*.ttf *.otf);;") + ::FileDialog::AllFilesFilter(),
				[boxWeak, state, applyFamily, rebuildLists](::FileDialog::OpenResult &&res) {
					if (res.paths.isEmpty() || res.paths.front().isEmpty()) {
						return;
					}
					QString err;
					const auto fam = FontManager::importLocalFontFile(res.paths.front(), &err);
					const auto b = boxWeak.get();
					if (fam.isEmpty()) {
						if (b) {
							b->showToast(err);
						}
						return;
					}
					applyFamily(fam, state->activeRole);
					(*rebuildLists)();
				});
		});

		resetBtn->setClickedCallback([boxWeak = base::make_weak(box.get()), state, rebuildLists] {
			FontManager::resetToDefaults();
			state->previewUi = QString();
			state->previewMono = QString();
			if (state->previewWidget) {
				state->previewWidget->clearHoverPreview();
				state->previewWidget->setActiveFonts(QString(), QString());
			}
			if (state->restartBannerWrap) {
				state->restartBannerWrap->toggle(
					FontManager::restartPending(),
					anim::type::instant);
			}
			if (const auto b = boxWeak.get()) {
				b->showToast(Spark::Tr(
					"Reset UI and Monospace fonts to system default.",
					"Шрифты интерфейса и кода сброшены к системным.",
					"UI- und Monospace-Schriften auf Standard zurückgesetzt."));
			}
			(*rebuildLists)();
		});

		// React to background AssetInstaller download progress/completion
		AssetInstaller::instance().stateChanges(
		) | rpl::on_next([boxWeak = base::make_weak(box.get()), state, applyFamily, rebuildLists](
				const AssetTransferState &ts) {
			if (!ts.id.startsWith(QStringLiteral("font:"))) {
				return;
			}
			const auto fid = ts.id.mid(5);
			const auto *entry = FontCatalog::findById(fid);
			if (ts.status == AssetTransferStatus::Completed && entry) {
				QString regErr;
				const auto regFam = FontManager::registerFontDirectory(
					FontCatalog::installDirFor(*entry),
					&regErr);
				const auto chosen = regFam.isEmpty() ? entry->qtFamilyName : regFam;
				applyFamily(chosen, entry->role);
				if (const auto b = boxWeak.get()) {
					b->showToast(Spark::Tr(
						"Installed & applied %1!",
						"Установлен и применён шрифт %1!",
						"%1 installiert & angewendet!").arg(entry->displayName));
				}
			} else if (ts.status == AssetTransferStatus::Failed) {
				if (const auto b = boxWeak.get()) {
					b->showToast(Spark::Tr(
						"Font download failed: %1",
						"Ошибка загрузки шрифта: %1",
						"Schrift-Download fehlgeschlagen: %1").arg(ts.errorMessage));
				}
			}
			(*rebuildLists)();
		}, box->lifetime());

		(*rebuildLists)();

		box->addButton(
			Spark::TrValue("Close", "Закрыть", "Schließen"),
			[box] { box->closeBox(); });
	});

	ShowFontBox(controller, fallbackParent, std::move(box));
}

} // namespace Spark::Ui

#endif // SPARK_DESKTOP_BUILD
