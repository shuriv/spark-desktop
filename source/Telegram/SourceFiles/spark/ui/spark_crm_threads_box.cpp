// Spark Desktop - Native Telegram UI for Snooze Chat, Text Snippets,
// Peer Identity History, Peer CRM Tags, and Megagroup Reply Thread Tree.
#include "spark/ui/spark_nextgen_ui.h"

#if defined(SPARK_DESKTOP_BUILD)

#include "spark/features/spark_nextgen.h"
#include "spark/spark_i18n.h"
#include "spark/spark_settings.h"

#include "base/timer.h"
#include "base/weak_ptr.h"
#include "boxes/abstract_box.h"
#include "core/application.h"
#include "data/data_peer.h"
#include "data/data_session.h"
#include "data/notify/data_notify_settings.h"
#include "data/notify/data_peer_notify_settings.h"
#include "history/history.h"
#include "history/history_item.h"
#include "history/view/history_view_element.h"
#include "main/main_account.h"
#include "main/main_domain.h"
#include "main/main_session.h"
#include "settings/settings_common.h"
#include "ui/abstract_button.h"
#include "ui/layers/generic_box.h"
#include "ui/painter.h"
#include "ui/rp_widget.h"
#include "ui/toast/toast.h"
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
#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "styles/style_settings.h"
#include "styles/style_widgets.h"

#include <QtCore/QDateTime>
#include <QtCore/QLocale>
#include <QtCore/QTime>
#include <QtGui/QClipboard>
#include <QtGui/QFont>
#include <QtGui/QFontMetrics>
#include <QtGui/QGuiApplication>
#include <QtGui/QPainter>
#include <QtGui/QPainterPath>

#include <crl/crl_on_main.h>
#include <rpl/rpl.h>

#include <algorithm>
#include <map>
#include <memory>
#include <set>
#include <utility>
#include <vector>

namespace Spark::Ui {
namespace {

struct CrmPreset {
	const char *en = "";
	const char *ru = "";
	const char *de = "";
	QRgb rgb = 0;
};

constexpr CrmPreset kCrmPresets[] = {
	{ "VIP", "VIP", "VIP", 0xFFE5A93B },
	{ "Work", "Работа", "Arbeit", 0xFF3B82F6 },
	{ "Client", "Клиент", "Kunde", 0xFF10B981 },
	{ "Priority", "Приоритет", "Priorität", 0xFFEF4444 },
	{ "Friend", "Друг", "Freund", 0xFF8B5CF6 },
};

[[nodiscard]] AccountId AccountIdForController(
		not_null<Window::SessionController*> controller) {
	return static_cast<AccountId>(controller->session().userId().bare);
}

[[nodiscard]] Main::Session *FindSessionForAccount(AccountId accountId) {
	for (const auto &entry : Core::App().domain().accounts()) {
		if (!entry.account) {
			continue;
		}
		if (auto *session = entry.account->maybeSession()) {
			if (static_cast<AccountId>(session->userId().bare) == accountId) {
				return session;
			}
		}
	}
	return nullptr;
}

[[nodiscard]] QString FormatSnoozeWakeTime(qint64 wakeAtMs) {
	if (wakeAtMs <= 0) {
		return Spark::Tr("Unknown", "Неизвестно", "Unbekannt");
	}
	const auto dt = QDateTime::fromMSecsSinceEpoch(wakeAtMs).toLocalTime();
	return QLocale().toString(dt, QLocale::ShortFormat);
}

[[nodiscard]] QString FormatCountdown(qint64 wakeAtMs, qint64 nowMs) {
	const auto diffSec = (wakeAtMs - nowMs) / 1000LL;
	if (diffSec <= 0) {
		return Spark::Tr("Due now", "Пора открыть", "Jetzt fällig");
	}
	const auto totalMins = (diffSec + 59) / 60;
	const auto days = totalMins / (60 * 24);
	const auto hours = (totalMins / 60) % 24;
	const auto mins = totalMins % 60;
	if (days > 0) {
		return Spark::Tr(
			"in %1d %2h",
			"через %1д %2ч",
			"in %1T %2Std").arg(days).arg(hours);
	}
	if (hours > 0) {
		return Spark::Tr(
			"in %1h %2m",
			"через %1ч %2м",
			"in %1Std %2Min").arg(hours).arg(mins);
	}
	return Spark::Tr(
		"in %1m",
		"через %1м",
		"in %1Min").arg(std::max<qint64>(1, mins));
}

[[nodiscard]] QString DescribeThreadItemPreview(not_null<HistoryItem*> item) {
	auto text = item->originalText().text;
	text.replace(u'\n', u' ');
	text = text.trimmed();
	if (!text.isEmpty()) {
		return text.left(200);
	}
	if (item->media()) {
		return Spark::Tr(
			"[Media message]",
			"[Медиасообщение]",
			"[Mediennachricht]");
	}
	return Spark::Tr("[Message]", "[Сообщение]", "[Nachricht]");
}

void ShowCustomCrmTagBox(
		not_null<Window::SessionController*> controller,
		PeerId peerId,
		const QString &peerName) {
	const auto accountId = AccountIdForController(controller);
	const auto current = NextGen::peerCrmTag(accountId, peerId);

	auto box = Box([=](not_null<::Ui::GenericBox*> box) {
		const auto selectedColor = box->lifetime().make_state<QColor>(
			current.color.isValid() ? current.color : QColor(0xFF3B82F6));

		box->setTitle(rpl::single(Spark::Tr(
			"Custom CRM Tag · %1",
			"Свой CRM-тег · %1",
			"Benutzerdefiniertes CRM-Tag · %1").arg(peerName)));
		box->setWidth(st::boxWidth);

		const auto layout = box->verticalLayout();
		::Ui::AddSkip(layout);

		const auto labelField = box->addRow(
			object_ptr<::Ui::InputField>(
				box,
				st::defaultInputField,
				::Ui::InputField::Mode::SingleLine,
				Spark::TrValue(
					"Tag label (e.g. Partner, Lead, Family)...",
					"Название тега (напр. Партнёр, Лид, Семья)...",
					"Tag-Bezeichnung (z. B. Partner, Lead, Familie)..."),
				current.label),
			st::boxRowPadding);
		box->setFocusCallback([=] {
			labelField->setFocusFast();
		});

		::Ui::AddSkip(layout);
		::Ui::AddSubsectionTitle(
			layout,
			Spark::TrValue("Tag Color", "Цвет тега", "Tag-Farbe"));

		const auto colorBar = box->addRow(
			object_ptr<::Ui::RpWidget>(box),
			st::boxRowPadding);
		colorBar->resize(colorBar->width(), 36);
		colorBar->setMinimumHeight(36);

		std::vector<::Ui::AbstractButton*> chips;
		for (const auto &preset : kCrmPresets) {
			const auto chipColor = QColor::fromRgb(preset.rgb);
			const auto chipLabel = Spark::Tr(preset.en, preset.ru, preset.de);
			const auto chip = ::Ui::CreateChild<::Ui::AbstractButton>(colorBar);
			chip->setPointerCursor(true);
			chip->paintRequest() | rpl::on_next([=] {
				QPainter p(chip);
				p.setRenderHint(QPainter::Antialiasing, true);
				const auto r = QRectF(chip->rect()).adjusted(1, 1, -1, -1);
				const auto active = (*selectedColor == chipColor);
				QPainterPath path;
				path.addRoundedRect(r, 8.0, 8.0);
				auto bg = chipColor;
				bg.setAlpha(active ? 225 : (chip->isOver() ? 110 : 60));
				p.fillPath(path, bg);
				p.setPen(QPen(chipColor, active ? 2.0 : 1.0));
				p.drawPath(path);
				p.setPen(active ? QColor(255, 255, 255) : st::windowFg->c);
				auto f = p.font();
				f.setPointSizeF(9.0);
				f.setWeight(active ? QFont::DemiBold : QFont::Normal);
				p.setFont(f);
				p.drawText(r, Qt::AlignCenter, chipLabel);
			}, chip->lifetime());
			chip->setClickedCallback([=] {
				*selectedColor = chipColor;
				colorBar->update();
			});
			chips.push_back(chip);
		}

		colorBar->widthValue() | rpl::on_next([=](int w) {
			if (w <= 0 || chips.empty()) {
				return;
			}
			const auto gap = 6;
			const auto count = int(chips.size());
			const auto chipW = std::max(44, (w - gap * (count - 1)) / count);
			int x = 0;
			for (auto *chip : chips) {
				chip->setGeometry(x, 2, chipW, 30);
				x += chipW + gap;
			}
		}, colorBar->lifetime());

		box->addLeftButton(
			Spark::TrValue("Clear", "Убрать", "Entfernen"),
			[=] {
				NextGen::clearPeerCrmTag(accountId, peerId);
				SparkSettings::publish(u"NextGen.StickyBarChanged"_q);
				box->showToast(Spark::Tr(
					"CRM tag removed.",
					"CRM-тег удалён.",
					"CRM-Tag entfernt."));
				box->closeBox();
			});

		box->addButton(
			Spark::TrValue("Save", "Сохранить", "Speichern"),
			[=] {
				const auto text = labelField->getLastText().trimmed();
				if (text.isEmpty()) {
					labelField->showError();
					box->showToast(Spark::Tr(
						"Enter a CRM tag label or press Clear.",
						"Введите название тега или нажмите «Убрать».",
						"Gib ein CRM-Label ein oder klicke auf Entfernen."));
					return;
				}
				NextGen::setPeerCrmTag(accountId, peerId, text, *selectedColor);
				SparkSettings::publish(u"NextGen.StickyBarChanged"_q);
				box->showToast(Spark::Tr(
					"CRM tag saved: [%1]",
					"CRM-тег сохранён: [%1]",
					"CRM-Tag gespeichert: [%1]").arg(text));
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

} // namespace

void PopulateSnoozeSubmenu(
		::Ui::PopupMenu *menu,
		Window::SessionController *controller,
		PeerData *peer) {
	if (!menu || !controller || !peer) {
		return;
	}
	const auto accountId = AccountIdForController(controller);
	const auto peerId = static_cast<PeerId>(peer->id.value);
	const auto peerName = peer->name();
	const auto weakCtrl = base::make_weak(controller);

	auto submenu = std::make_unique<::Ui::PopupMenu>(
		menu,
		st::popupMenuWithIcons);

	const auto applySnooze = [=](qint64 wakeAtMs) {
		const auto strong = weakCtrl.get();
		if (!strong) {
			return;
		}
		NextGen::snoozeChat(accountId, peerId, wakeAtMs, peerName);
		const auto nowMs = QDateTime::currentMSecsSinceEpoch();
		const auto muteSecs = std::clamp<int>(
			static_cast<int>((wakeAtMs - nowMs) / 1000LL),
			60,
			365 * 86400);
		if (const auto target = strong->session().data().peerLoaded(
				::PeerId(peerId))) {
			strong->session().data().notifySettings().update(
				target,
				Data::MuteValue{ .period = muteSecs });
		}
		strong->showToast(Spark::Tr(
			"Chat snoozed until %1.",
			"Чат отложен до %1.",
			"Chat bis %1 zurückgestellt.").arg(FormatSnoozeWakeTime(wakeAtMs)));
	};

	submenu->addAction(
		Spark::Tr("1 Hour", "1 час", "1 Stunde"),
		[=] {
			applySnooze(QDateTime::currentMSecsSinceEpoch() + 3600LL * 1000LL);
		},
		&st::menuIconReschedule);

	submenu->addAction(
		Spark::Tr("3 Hours", "3 часа", "3 Stunden"),
		[=] {
			applySnooze(
				QDateTime::currentMSecsSinceEpoch() + 3LL * 3600LL * 1000LL);
		},
		&st::menuIconReschedule);

	submenu->addAction(
		Spark::Tr("Tonight 20:00", "Сегодня в 20:00", "Heute 20:00"),
		[=] {
			const auto nowMs = QDateTime::currentMSecsSinceEpoch();
			auto dt = QDateTime::currentDateTime();
			dt.setTime(QTime(20, 0, 0));
			if (dt.toMSecsSinceEpoch() <= nowMs + 60'000LL) {
				dt = dt.addDays(1);
			}
			applySnooze(dt.toMSecsSinceEpoch());
		},
		&st::menuIconSchedule);

	submenu->addAction(
		Spark::Tr("Tomorrow 09:00", "Завтра в 09:00", "Morgen 09:00"),
		[=] {
			auto dt = QDateTime::currentDateTime().addDays(1);
			dt.setTime(QTime(9, 0, 0));
			applySnooze(dt.toMSecsSinceEpoch());
		},
		&st::menuIconSchedule);

	submenu->addAction(
		Spark::Tr("Next Week", "На следующей неделе", "Nächste Woche"),
		[=] {
			auto dt = QDateTime::currentDateTime().addDays(7);
			dt.setTime(QTime(9, 0, 0));
			applySnooze(dt.toMSecsSinceEpoch());
		},
		&st::menuIconSchedule);

	if (NextGen::isChatSnoozed(accountId, peerId)) {
		submenu->addSeparator();
		submenu->addAction(
			Spark::Tr("Unsnooze", "Снять отложение", "Zurückstellung aufheben"),
			[=] {
				NextGen::unsnoozeChat(accountId, peerId);
				if (const auto strong = weakCtrl.get()) {
					if (const auto target = strong->session().data().peerLoaded(
							::PeerId(peerId))) {
						strong->session().data().notifySettings().update(
							target,
							Data::MuteValue{ .unmute = true });
					}
					strong->showToast(Spark::Tr(
						"Chat unsnoozed.",
						"Отложение чата снято.",
						"Chat-Zurückstellung aufgehoben."));
				}
			},
			&st::menuIconUnmute);
	}

	submenu->addSeparator();
	submenu->addAction(
		Spark::Tr(
			"View All Snoozed Chats...",
			"Все отложенные чаты...",
			"Alle zurückgestellten Chats..."),
		[=] {
			if (const auto strong = weakCtrl.get()) {
				ShowSnoozedChatsBox(strong);
			}
		},
		&st::menuIconManage);

	menu->addAction(
		Spark::Tr("Snooze Chat", "Отложить чат", "Chat zurückstellen"),
		std::move(submenu),
		&st::menuIconReschedule);
}

void ShowSnoozedChatsBox(Window::SessionController *controller) {
	if (!controller) {
		return;
	}
	const auto weakCtrl = base::make_weak(controller);

	auto box = Box([=](not_null<::Ui::GenericBox*> box) {
		box->setTitle(Spark::TrValue(
			"Snoozed Chats",
			"Отложенные чаты",
			"Zurückgestellte Chats"));
		box->setWidth(st::boxWideWidth);

		const auto layout = box->verticalLayout();
		::Ui::AddSkip(layout);

		const auto listLayout = box->addRow(
			object_ptr<::Ui::VerticalLayout>(box),
			QMargins());

		const auto rebuild = std::make_shared<Fn<void()>>();
		*rebuild = [=] {
			listLayout->clear();
			auto entries = NextGen::listSnoozedChats(0);
			std::sort(
				entries.begin(),
				entries.end(),
				[](const NextGen::SnoozedChatEntry &a,
					const NextGen::SnoozedChatEntry &b) {
					return a.wakeAtUnixMs < b.wakeAtUnixMs;
				});

			if (entries.isEmpty()) {
				listLayout->add(
					object_ptr<::Ui::FlatLabel>(
						listLayout,
						Spark::Tr(
							"No active snoozed chats.",
							"Нет активных отложенных чатов.",
							"Keine aktiven zurückgestellten Chats."),
						st::boxLabel),
					st::boxRowPadding);
			} else {
				const auto nowMs = QDateTime::currentMSecsSinceEpoch();
				for (const auto &entry : entries) {
					auto title = entry.peerTitle;
					auto *entrySession = FindSessionForAccount(entry.accountId);
					if (title.isEmpty() && entrySession) {
						if (const auto p = entrySession->data().peerLoaded(
								::PeerId(entry.peerId))) {
							title = p->name();
						}
					}
					if (title.isEmpty()) {
						title = Spark::Tr("Chat %1", "Чат %1", "Chat %1")
							.arg(entry.peerId);
					}
					const auto subtitle = u"%1 · %2"_q.arg(
						FormatCountdown(entry.wakeAtUnixMs, nowMs),
						FormatSnoozeWakeTime(entry.wakeAtUnixMs));

					const auto row = listLayout->add(
						object_ptr<::Ui::RpWidget>(listLayout),
						st::boxRowPadding);
					row->resize(row->width(), 52);
					row->setMinimumHeight(52);

					const auto titleLbl = ::Ui::CreateChild<::Ui::FlatLabel>(
						row,
						title,
						st::boxLabel);
					const auto subLbl = ::Ui::CreateChild<::Ui::FlatLabel>(
						row,
						subtitle,
						st::boxDividerLabel);

					const auto openBtn = ::Ui::CreateChild<::Ui::RoundButton>(
						row,
						Spark::TrValue("Open", "Открыть", "Öffnen"),
						st::defaultLightButton);
					openBtn->setTextTransform(
						::Ui::RoundButtonTextTransform::NoTransform);

					const auto unsnoozeBtn =
						::Ui::CreateChild<::Ui::RoundButton>(
							row,
							Spark::TrValue("Unsnooze", "Снять", "Aufheben"),
							st::defaultBoxButton);
					unsnoozeBtn->setTextTransform(
						::Ui::RoundButtonTextTransform::NoTransform);

					const auto openChat = [=] {
						auto *targetSession = FindSessionForAccount(
							entry.accountId);
						auto *targetCtrl = targetSession
							? targetSession->tryResolveWindow()
							: weakCtrl.get();
						if (!targetCtrl) {
							box->showToast(Spark::Tr(
								"Account session is not active.",
								"Сессия аккаунта не активна.",
								"Kontositzung ist nicht aktiv."));
							return;
						}
						targetCtrl->window().activate();
						targetCtrl->showPeerHistory(
							::PeerId(entry.peerId),
							Window::SectionShow::Way::ClearStack);
						box->closeBox();
					};
					openBtn->setClickedCallback(openChat);

					unsnoozeBtn->setClickedCallback([=] {
						NextGen::unsnoozeChat(entry.accountId, entry.peerId);
						if (auto *s = FindSessionForAccount(entry.accountId)) {
							if (const auto target = s->data().peerLoaded(
									::PeerId(entry.peerId))) {
								s->data().notifySettings().update(
									target,
									Data::MuteValue{ .unmute = true });
							}
						}
						box->showToast(Spark::Tr(
							"Unsnoozed %1.",
							"Отложение снято: %1.",
							"%1 wieder aktiviert.").arg(title));
						(*rebuild)();
					});

					row->widthValue() | rpl::on_next([=](int w) {
						if (w <= 0) {
							return;
						}
						const auto btnH = 28;
						const auto gap = 6;
						const auto unW = std::max(72, unsnoozeBtn->width());
						const auto opW = std::max(64, openBtn->width());
						unsnoozeBtn->setGeometry(w - unW, 12, unW, btnH);
						openBtn->setGeometry(
							w - unW - gap - opW,
							12,
							opW,
							btnH);
						const auto textW = std::max(
							80,
							w - unW - opW - gap * 2 - 8);
						titleLbl->resizeToWidth(textW);
						titleLbl->moveToLeft(0, 6);
						subLbl->resizeToWidth(textW);
						subLbl->moveToLeft(0, 27);
						row->resize(w, 52);
					}, row->lifetime());
				}
			}
			if (listLayout->width() > 0) {
				listLayout->resizeToWidth(listLayout->width());
			}
		};

		const auto timer = box->lifetime().make_state<base::Timer>([=] {
			(*rebuild)();
		});
		timer->callEach(crl::time(15000));

		(*rebuild)();
		box->addButton(
			Spark::TrValue("Close", "Закрыть", "Schließen"),
			[=] {
				box->closeBox();
			});
	});

	controller->show(std::move(box), ::Ui::LayerOption::KeepOther);
}

void ShowSnippetsManagerBox(Window::SessionController *controller) {
	if (!controller) {
		return;
	}

	auto box = Box([=](not_null<::Ui::GenericBox*> box) {
		box->setTitle(Spark::TrValue(
			"Smart Text Snippets",
			"Умные текстовые сниппеты",
			"Smarte Textbausteine"));
		box->setWidth(st::boxWideWidth);

		const auto layout = box->verticalLayout();
		::Ui::AddSkip(layout);

		const auto enabledToggle = ::Settings::AddButtonWithIcon(
			layout,
			Spark::TrValue(
				"Enable Smart Text Snippets",
				"Включить умные текстовые сниппеты",
				"Smarte Textbausteine aktivieren"),
			st::settingsButtonNoIcon);
		enabledToggle->toggleOn(rpl::single(NextGen::textSnippetsEnabled()));
		enabledToggle->toggledChanges(
		) | rpl::on_next([](bool enabled) {
			NextGen::setTextSnippetsEnabled(enabled);
		}, enabledToggle->lifetime());

		::Ui::AddDividerText(
			layout,
			Spark::TrValue(
				"Type a trigger like ;sig followed by Space or Tab in any chat "
				"composer to expand it. Supported placeholders: "
				"{peer_name}, {my_name}, {date}, {time}, {clipboard}.",
				"Введите триггер вроде ;sig и нажмите Пробел или Tab в поле "
				"ввода чата для автоподстановки. Доступные переменные: "
				"{peer_name}, {my_name}, {date}, {time}, {clipboard}.",
				"Gib ein Kürzel wie ;sig gefolgt von Leertaste oder Tab ein, "
				"um es zu erweitern. Platzhalter: "
				"{peer_name}, {my_name}, {date}, {time}, {clipboard}."));

		::Ui::AddSkip(layout);
		::Ui::AddSubsectionTitle(
			layout,
			Spark::TrValue(
				"Add or Update Snippet",
				"Добавить или обновить сниппет",
				"Baustein hinzufügen oder aktualisieren"));

		const auto triggerField = box->addRow(
			object_ptr<::Ui::InputField>(
				box,
				st::defaultInputField,
				::Ui::InputField::Mode::SingleLine,
				Spark::TrValue(
					"Trigger (e.g. ;addr or ;sig)...",
					"Триггер (напр. ;addr или ;sig)...",
					"Kürzel (z. B. ;addr oder ;sig)...")),
			st::boxRowPadding);

		const auto bodyField = box->addRow(
			object_ptr<::Ui::InputField>(
				box,
				st::defaultInputField,
				::Ui::InputField::Mode::MultiLine,
				Spark::TrValue(
					"Expanded body (supports {peer_name}, {my_name}, {date}, "
					"{time}, {clipboard})...",
					"Текст подстановки (поддержка {peer_name}, {my_name}, "
					"{date}, {time}, {clipboard})...",
					"Erweiterungstext (unterstützt {peer_name}, {my_name}, "
					"{date}, {time}, {clipboard})...")),
			st::boxRowPadding);
		bodyField->setMinHeight(72);
		bodyField->setMaxHeight(160);

		box->setFocusCallback([=] {
			triggerField->setFocusFast();
		});

		const auto listLayout = std::make_shared<::Ui::VerticalLayout*>(nullptr);
		const auto rebuildList = std::make_shared<Fn<void()>>();

		::Settings::AddButtonWithIcon(
			layout,
			Spark::TrValue(
				"Save Snippet",
				"Сохранить сниппет",
				"Baustein speichern"),
			st::settingsButtonLight,
			{ &st::menuIconAdd }
		)->setClickedCallback([=] {
			auto trigger = triggerField->getLastText().trimmed();
			const auto body = bodyField->getLastText();
			if (trigger.isEmpty() || trigger.contains(u' ')) {
				triggerField->showError();
				box->showToast(Spark::Tr(
					"Enter a single-word trigger (e.g. ;sig).",
					"Введите триггер без пробелов (напр. ;sig).",
					"Gib ein Kürzel ohne Leerzeichen ein (z. B. ;sig)."));
				return;
			}
			if (!trigger.startsWith(u';')) {
				trigger.prepend(u';');
			}
			if (body.trimmed().isEmpty()) {
				bodyField->showError();
				box->showToast(Spark::Tr(
					"Enter the snippet body text.",
					"Введите текст подстановки сниппета.",
					"Gib den Baustein-Text ein."));
				return;
			}
			NextGen::upsertTextSnippet(trigger, body);
			triggerField->clear();
			bodyField->clear();
			box->showToast(Spark::Tr(
				"Saved snippet %1.",
				"Сниппет %1 сохранён.",
				"Baustein %1 gespeichert.").arg(trigger));
			if (*rebuildList) {
				(*rebuildList)();
			}
		});

		::Ui::AddSkip(layout);
		::Ui::AddSubsectionTitle(
			layout,
			Spark::TrValue(
				"Saved Snippets (Click to Edit)",
				"Сохранённые сниппеты (нажмите для правки)",
				"Gespeicherte Bausteine (zum Bearbeiten klicken)"));

		*listLayout = box->addRow(
			object_ptr<::Ui::VerticalLayout>(box),
			QMargins());

		*rebuildList = [=] {
			const auto list = *listLayout;
			if (!list) {
				return;
			}
			list->clear();
			const auto snippets = NextGen::listTextSnippets();
			if (snippets.isEmpty()) {
				list->add(
					object_ptr<::Ui::FlatLabel>(
						list,
						Spark::Tr(
							"No snippets saved yet.",
							"Сохранённых сниппетов пока нет.",
							"Noch keine Bausteine gespeichert."),
						st::boxLabel),
					st::boxRowPadding);
			} else {
				for (const auto &s : snippets) {
					auto preview = s.body;
					preview.replace(u'\n', u' ');
					preview = preview.trimmed().left(80);

					const auto row = list->add(
						object_ptr<::Ui::RpWidget>(list),
						st::boxRowPadding);
					row->resize(row->width(), 48);
					row->setMinimumHeight(48);

					const auto editArea =
						::Ui::CreateChild<::Ui::AbstractButton>(row);
					editArea->setPointerCursor(true);
					const auto trigLbl = ::Ui::CreateChild<::Ui::FlatLabel>(
						editArea,
						s.trigger,
						st::boxLabel);
					const auto bodyLbl = ::Ui::CreateChild<::Ui::FlatLabel>(
						editArea,
						preview,
						st::boxDividerLabel);
					trigLbl->setAttribute(Qt::WA_TransparentForMouseEvents);
					bodyLbl->setAttribute(Qt::WA_TransparentForMouseEvents);

					editArea->setClickedCallback([=] {
						triggerField->setText(s.trigger);
						bodyField->setText(s.body);
						bodyField->setFocusFast();
					});

					const auto delBtn = ::Ui::CreateChild<::Ui::RoundButton>(
						row,
						Spark::TrValue("Delete", "Удалить", "Löschen"),
						st::defaultBoxButton);
					delBtn->setTextTransform(
						::Ui::RoundButtonTextTransform::NoTransform);
					delBtn->setClickedCallback([=] {
						NextGen::removeTextSnippet(s.trigger);
						box->showToast(Spark::Tr(
							"Deleted snippet %1.",
							"Сниппет %1 удалён.",
							"Baustein %1 gelöscht.").arg(s.trigger));
						(*rebuildList)();
					});

					row->widthValue() | rpl::on_next([=](int w) {
						if (w <= 0) {
							return;
						}
						const auto delW = std::max(72, delBtn->width());
						delBtn->setGeometry(w - delW, 10, delW, 28);
						const auto leftW = std::max(80, w - delW - 8);
						editArea->setGeometry(0, 0, leftW, 48);
						trigLbl->resizeToWidth(leftW);
						trigLbl->moveToLeft(0, 4);
						bodyLbl->resizeToWidth(leftW);
						bodyLbl->moveToLeft(0, 24);
						row->resize(w, 48);
					}, row->lifetime());
				}
			}
			if (list->width() > 0) {
				list->resizeToWidth(list->width());
			}
		};

		(*rebuildList)();
		box->addButton(
			Spark::TrValue("Close", "Закрыть", "Schließen"),
			[=] {
				box->closeBox();
			});
	});

	controller->show(std::move(box), ::Ui::LayerOption::KeepOther);
}

void ShowPeerIdentityHistoryBox(
		Window::SessionController *controller,
		PeerData *peer) {
	if (!controller || !peer) {
		return;
	}
	const auto accountId = AccountIdForController(controller);
	const auto peerId = static_cast<PeerId>(peer->id.value);
	const auto peerName = peer->name();
	const auto events = NextGen::peerIdentityHistory(accountId, peerId, 200);

	auto box = Box([=](not_null<::Ui::GenericBox*> box) {
		box->setTitle(rpl::single(Spark::Tr(
			"Identity History · %1",
			"История профилей · %1",
			"Identitätsverlauf · %1").arg(peerName)));
		box->setWidth(st::boxWideWidth);

		const auto layout = box->verticalLayout();
		::Ui::AddSkip(layout);

		const auto logToggle = ::Settings::AddButtonWithIcon(
			layout,
			Spark::TrValue(
				"Track Name & @username Changes",
				"Записывать смену имени и @username",
				"Namens- & @username-Änderungen protokollieren"),
			st::settingsButtonNoIcon);
		logToggle->toggleOn(rpl::single(NextGen::peerIdentityLogEnabled()));
		logToggle->toggledChanges(
		) | rpl::on_next([](bool enabled) {
			NextGen::setPeerIdentityLogEnabled(enabled);
		}, logToggle->lifetime());

		::Ui::AddSkip(layout);
		::Ui::AddSubsectionTitle(
			layout,
			Spark::TrValue(
				"Recorded Changes",
				"Зафиксированные изменения",
				"Aufgezeichnete Änderungen"));

		if (events.isEmpty()) {
			box->addRow(
				object_ptr<::Ui::FlatLabel>(
					box,
					Spark::Tr(
						"No name or @username changes recorded for this chat yet.",
						"Для этого чата пока не зафиксированы изменения имени "
						"или @username.",
						"Für diesen Chat wurden noch keine Namens- oder "
						"@username-Änderungen aufgezeichnet."),
					st::boxLabel),
				st::boxRowPadding);
		} else {
			QStringList copyAllLines;
			const auto emptyText = Spark::Tr("(empty)", "(пусто)", "(leer)");

			for (const auto &ev : events) {
				const auto isUsername = (ev.field == u"username"_q);
				const auto fieldLabel = isUsername
					? Spark::Tr("@username", "@username", "@username")
					: Spark::Tr("Name", "Имя", "Name");
				const auto formatVal = [&](const QString &val) {
					if (val.trimmed().isEmpty()) {
						return emptyText;
					}
					if (isUsername && !val.startsWith(u'@')) {
						return u"@"_q + val;
					}
					return val;
				};
				const auto oldStr = formatVal(ev.oldValue);
				const auto newStr = formatVal(ev.newValue);
				const auto timeStr = (ev.changedAtUnixSec > 0)
					? QDateTime::fromSecsSinceEpoch(ev.changedAtUnixSec)
						.toLocalTime()
						.toString(u"dd.MM.yyyy HH:mm"_q)
					: Spark::Tr("Unknown time", "Неизвестно", "Unbekannt");

				const auto transition = u"%1 \u2192 %2"_q.arg(oldStr, newStr);
				const auto lineText = u"[%1] %2: %3"_q.arg(
					timeStr,
					fieldLabel,
					transition);
				copyAllLines.push_back(lineText);

				const auto row = layout->add(
					object_ptr<::Ui::RpWidget>(layout),
					st::boxRowPadding);
				row->resize(row->width(), 46);
				row->setMinimumHeight(46);

				const auto titleLbl = ::Ui::CreateChild<::Ui::FlatLabel>(
					row,
					u"%1 · %2"_q.arg(fieldLabel, timeStr),
					st::boxDividerLabel);
				const auto valLbl = ::Ui::CreateChild<::Ui::FlatLabel>(
					row,
					transition,
					st::boxLabel);
				const auto copyBtn = ::Ui::CreateChild<::Ui::RoundButton>(
					row,
					Spark::TrValue("Copy", "Копировать", "Kopieren"),
					st::defaultLightButton);
				copyBtn->setTextTransform(
					::Ui::RoundButtonTextTransform::NoTransform);
				copyBtn->setClickedCallback([=] {
					QGuiApplication::clipboard()->setText(lineText);
					box->showToast(Spark::Tr(
						"Copied change entry to clipboard.",
						"Запись скопирована в буфер обмена.",
						"Eintrag in die Zwischenablage kopiert."));
				});

				row->widthValue() | rpl::on_next([=](int w) {
					if (w <= 0) {
						return;
					}
					const auto btnW = std::max(68, copyBtn->width());
					copyBtn->setGeometry(w - btnW, 9, btnW, 28);
					const auto leftW = std::max(80, w - btnW - 8);
					titleLbl->resizeToWidth(leftW);
					titleLbl->moveToLeft(0, 4);
					valLbl->resizeToWidth(leftW);
					valLbl->moveToLeft(0, 22);
					row->resize(w, 46);
				}, row->lifetime());
			}

			const auto allJoined = copyAllLines.join(u"\n"_q);
			box->addLeftButton(
				Spark::TrValue(
					"Copy All",
					"Копировать всё",
					"Alle kopieren"),
				[=] {
					QGuiApplication::clipboard()->setText(allJoined);
					box->showToast(Spark::Tr(
						"Copied %1 event(s) to clipboard.",
						"Скопировано записей: %1.",
						"%1 Einträge kopiert.").arg(events.size()));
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

void PopulatePeerCrmTagSubmenu(
		::Ui::PopupMenu *menu,
		Window::SessionController *controller,
		PeerData *peer) {
	if (!menu || !controller || !peer) {
		return;
	}
	const auto accountId = AccountIdForController(controller);
	const auto peerId = static_cast<PeerId>(peer->id.value);
	const auto peerName = peer->name();
	const auto weakCtrl = base::make_weak(controller);
	const auto currentTag = NextGen::peerCrmTag(accountId, peerId);

	auto submenu = std::make_unique<::Ui::PopupMenu>(
		menu,
		st::popupMenuWithIcons);

	for (const auto &preset : kCrmPresets) {
		const auto label = Spark::Tr(preset.en, preset.ru, preset.de);
		const auto color = QColor::fromRgb(preset.rgb);
		const auto active = (currentTag.label == label);
		const auto display = active
			? u"\u2713 [%1]"_q.arg(label)
			: u"[%1]"_q.arg(label);
		submenu->addAction(
			display,
			[=] {
				NextGen::setPeerCrmTag(accountId, peerId, label, color);
				SparkSettings::publish(u"NextGen.StickyBarChanged"_q);
				if (const auto strong = weakCtrl.get()) {
					strong->showToast(Spark::Tr(
						"CRM tag set: [%1]",
						"Установлен CRM-тег: [%1]",
						"CRM-Tag gesetzt: [%1]").arg(label));
				}
			},
			&st::menuIconTagFilter);
	}

	submenu->addSeparator();
	submenu->addAction(
		Spark::Tr("Custom Label...", "Свой тег...", "Eigenes Label..."),
		[=] {
			if (const auto strong = weakCtrl.get()) {
				ShowCustomCrmTagBox(strong, peerId, peerName);
			}
		},
		&st::menuIconTagEdit);

	if (!currentTag.label.isEmpty()) {
		submenu->addAction(
			Spark::Tr("Clear CRM Tag", "Убрать CRM-тег", "CRM-Tag entfernen"),
			[=] {
				NextGen::clearPeerCrmTag(accountId, peerId);
				SparkSettings::publish(u"NextGen.StickyBarChanged"_q);
				if (const auto strong = weakCtrl.get()) {
					strong->showToast(Spark::Tr(
						"CRM tag cleared.",
						"CRM-тег удалён.",
						"CRM-Tag entfernt."));
				}
			},
			&st::menuIconTagRemove);
	}

	menu->addAction(
		Spark::Tr("Peer CRM Tag", "CRM-тег чата", "Chat-CRM-Tag"),
		std::move(submenu),
		&st::menuIconTagAdd);
}

void ShowReplyThreadTreeBox(
		Window::SessionController *controller,
		HistoryItem *seedItem) {
	if (!controller || !seedItem) {
		return;
	}
	const auto history = seedItem->history();
	const auto peer = history->peer;
	const auto tdPeerId = peer->id;
	const auto seedId = seedItem->id;
	const auto weakCtrl = base::make_weak(controller);

	// 1. Walk replyToId() ancestors up to the root loaded message in history.
	std::set<::MsgId> ancestorVisited;
	HistoryItem *rootItem = seedItem;
	while (rootItem && ancestorVisited.insert(rootItem->id).second) {
		const auto parentId = rootItem->replyToId();
		if (!parentId) {
			break;
		}
		if (auto *parent = history->owner().message(tdPeerId, parentId)) {
			if (parent->history() == history) {
				rootItem = parent;
				continue;
			}
		}
		break;
	}

	// 2. Scan loaded blocks in history to build parent -> children adjacency map.
	std::map<::MsgId, HistoryItem*> loadedById;
	std::map<::MsgId, std::vector<HistoryItem*>> childrenByParent;
	for (const auto &block : history->blocks) {
		for (const auto &element : block->messages) {
			const auto item = element->data();
			if (!item || !item->id) {
				continue;
			}
			if (loadedById.emplace(item->id, item).second) {
				if (const auto parentId = item->replyToId()) {
					childrenByParent[parentId].push_back(item);
				}
			}
		}
	}
	if (rootItem && rootItem->id) {
		loadedById.emplace(rootItem->id, rootItem);
	}
	for (auto &[parentId, vec] : childrenByParent) {
		std::sort(
			vec.begin(),
			vec.end(),
			[](const HistoryItem *a, const HistoryItem *b) {
				if (a->date() != b->date()) {
					return a->date() < b->date();
				}
				return a->id < b->id;
			});
	}

	struct ThreadNode {
		::MsgId id = 0;
		int depth = 0;
		QString author;
		QString timeStr;
		QString preview;
		bool isSeed = false;
	};
	std::vector<ThreadNode> nodes;
	std::set<::MsgId> dfsVisited;

	auto dfs = [&](auto &self, HistoryItem *cur, int depth) -> void {
		if (!cur || !cur->id || !dfsVisited.insert(cur->id).second) {
			return;
		}
		const auto dt = QDateTime::fromSecsSinceEpoch(cur->date()).toLocalTime();
		nodes.push_back(ThreadNode{
			.id = cur->id,
			.depth = std::clamp(depth, 0, 6),
			.author = cur->from()->name(),
			.timeStr = dt.toString(u"HH:mm"_q),
			.preview = DescribeThreadItemPreview(cur),
			.isSeed = (cur->id == seedId),
		});
		if (const auto found = childrenByParent.find(cur->id);
			found != childrenByParent.end()) {
			for (HistoryItem *child : found->second) {
				self(self, child, depth + 1);
			}
		}
	};
	dfs(dfs, rootItem, 0);

	const auto sharedNodes = std::make_shared<std::vector<ThreadNode>>(
		std::move(nodes));
	const auto peerName = peer->name();

	auto box = Box([=](not_null<::Ui::GenericBox*> box) {
		box->setTitle(rpl::single(Spark::Tr(
			"Reply Thread Tree · %1",
			"Дерево ответов · %1",
			"Antwortbaum · %1").arg(peerName)));
		box->setWidth(st::boxWideWidth);

		const auto layout = box->verticalLayout();
		::Ui::AddSkip(layout);
		::Ui::AddSubsectionTitle(
			layout,
			rpl::single(Spark::Tr(
				"%1 message(s) in loaded thread",
				"Сообщений в загруженной ветке: %1",
				"%1 Nachricht(en) im geladenen Thread").arg(
				sharedNodes->size())));

		if (sharedNodes->empty()) {
			box->addRow(
				object_ptr<::Ui::FlatLabel>(
					box,
					Spark::Tr(
						"No reply thread messages loaded.",
						"Сообщения ветки ответов не загружены.",
						"Keine Antworten im Thread geladen."),
					st::boxLabel),
				st::boxRowPadding);
		} else {
			for (const auto &node : *sharedNodes) {
				const auto row = layout->add(
					object_ptr<::Ui::AbstractButton>(layout),
					QMargins(12, 2, 12, 2));
				row->setPointerCursor(true);
				row->resize(row->width(), 52);
				row->setMinimumHeight(52);

				const auto nodeId = node.id;
				const auto depth = node.depth;
				const auto isSeed = node.isSeed;
				const auto header = isSeed
					? Spark::Tr(
						"[%1 · %2] ★",
						"[%1 · %2] ★",
						"[%1 · %2] ★").arg(node.author, node.timeStr)
					: u"[%1 · %2]"_q.arg(node.author, node.timeStr);
				const auto preview = node.preview;

				row->paintRequest() | rpl::on_next([=] {
					QPainter p(row);
					p.setRenderHint(QPainter::Antialiasing, true);
					const auto bounds = QRectF(row->rect()).adjusted(
						1,
						1,
						-1,
						-1);

					if (isSeed) {
						auto bg = st::windowActiveTextFg->c;
						bg.setAlpha(28);
						QPainterPath path;
						path.addRoundedRect(bounds, 8.0, 8.0);
						p.fillPath(path, bg);
						p.setPen(QPen(st::windowActiveTextFg->c, 1.2));
						p.drawPath(path);
					} else if (row->isOver()) {
						QPainterPath path;
						path.addRoundedRect(bounds, 8.0, 8.0);
						p.fillPath(path, st::windowBgOver->c);
					}

					const auto indentPx = 10 + depth * 18;
					auto guideColor = st::windowSubTextFg->c;
					guideColor.setAlpha(70);
					for (int d = 1; d <= depth; ++d) {
						const auto gx = 10 + (d - 1) * 18 + 6;
						p.setPen(QPen(guideColor, 1.5));
						p.drawLine(
							QPointF(gx, 6),
							QPointF(gx, bounds.height() - 6));
					}

					const auto textX = indentPx;
					const auto textW = std::max(
						60.0,
						bounds.width() - textX - 10.0);

					auto headFont = p.font();
					headFont.setPointSizeF(9.0);
					headFont.setWeight(QFont::DemiBold);
					p.setFont(headFont);
					p.setPen(isSeed
						? st::windowActiveTextFg->c
						: st::windowSubTextFg->c);
					const QFontMetrics headFm(headFont);
					p.drawText(
						QRectF(textX, 6, textW, 18),
						Qt::AlignLeft | Qt::AlignVCenter,
						headFm.elidedText(
							header,
							Qt::ElideRight,
							int(textW)));

					auto bodyFont = p.font();
					bodyFont.setPointSizeF(9.5);
					bodyFont.setWeight(QFont::Normal);
					p.setFont(bodyFont);
					p.setPen(st::windowFg->c);
					const QFontMetrics bodyFm(bodyFont);
					p.drawText(
						QRectF(textX, 25, textW, 22),
						Qt::AlignLeft | Qt::AlignVCenter,
						bodyFm.elidedText(
							preview,
							Qt::ElideRight,
							int(textW)));
				}, row->lifetime());

				row->setClickedCallback([=] {
					if (const auto strong = weakCtrl.get()) {
						strong->showPeerHistory(
							tdPeerId,
							Window::SectionShow::Way::ClearStack,
							nodeId);
					}
					box->closeBox();
				});
			}
		}

		box->addButton(
			Spark::TrValue("Close", "Закрыть", "Schließen"),
			[=] {
				box->closeBox();
			});
	});

	controller->show(std::move(box), ::Ui::LayerOption::KeepOther);
}

} // namespace Spark::Ui

#endif // SPARK_DESKTOP_BUILD
