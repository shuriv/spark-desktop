#include "spark/ui/spark_settings_box.h"

#include "spark/features/anti_delete_controller.h"
#include "spark/features/spark_media_radar.h"
#include "spark/features/spark_power_tools.h"
#include "spark/spark_host.h"
#include "spark/spark_runtime.h"
#include "spark/spark_settings.h"
#include "spark/ui/command_palette_box.h"
#include "spark/ui/plugin_settings_box.h"
#include "spark/ui/spark_batch3_ui.h"
#include "spark/ui/spark_power_boxes.h"

#include <QtCore/QFileInfo>
#include <QtCore/QPointer>

#include <rpl/rpl.h>

#include <algorithm>
#include <utility>
#include <vector>

#if defined(SPARK_DESKTOP_BUILD)
#include "spark/ai/spark_embedding_engine.h"
#include "spark/ai/spark_llama_engine.h"
#include "spark/ai/spark_whisper_engine.h"
#include "spark/plugins/spark_plugin_engine.h"

#include "boxes/abstract_box.h"
#include "core/application.h"
#include "core/core_settings.h"
#include "core/file_utilities.h"
#include "main/main_account.h"
#include "main/main_domain.h"
#include "main/main_session.h"
#include "settings.h"
#include "settings/settings_common.h"
#include "settings/settings_common_session.h"
#include "ui/boxes/confirm_box.h"
#include "ui/boxes/single_choice_box.h"
#include "ui/layers/generic_box.h"
#include "ui/painter.h"
#include "ui/toast/toast.h"
#include "ui/ui_utility.h"
#include "ui/vertical_list.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/continuous_sliders.h"
#include "ui/widgets/labels.h"
#include "ui/widgets/popup_menu.h"
#include "ui/wrap/vertical_layout.h"
#include "window/window_controller.h"
#include "window/window_session_controller.h"
#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "styles/style_settings.h"

#include <QtCore/QDir>
#include <QtCore/QThread>
#include <QtGui/QLinearGradient>
#include <QtGui/QPainterPath>
#else // SPARK_DESKTOP_BUILD
#include <QtCore/QSignalBlocker>
#include <QtWidgets/QApplication>
#include <QtWidgets/QCheckBox>
#include <QtWidgets/QDialogButtonBox>
#include <QtWidgets/QFileDialog>
#include <QtWidgets/QGroupBox>
#include <QtWidgets/QLabel>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QScrollArea>
#include <QtWidgets/QSpinBox>
#include <QtWidgets/QTabWidget>
#include <QtWidgets/QVBoxLayout>
#endif // SPARK_DESKTOP_BUILD

namespace Spark::Ui {

#if defined(SPARK_DESKTOP_BUILD)
namespace {

constexpr auto kDefaultBubbleRadius = 17;
constexpr auto kMinBubbleRadius = 4;
constexpr auto kMaxBubbleRadius = 24;

void ShowSparkLayerBox(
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

void ShowSparkToast(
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

[[nodiscard]] QPainterPath MakeFourPointStarPath(
		QPointF center,
		float64 outerRadius,
		float64 waistFactor = 0.08) {
	const auto c = outerRadius * waistFactor;
	auto path = QPainterPath();
	path.moveTo(center.x(), center.y() - outerRadius);
	path.quadTo(
		center.x() + c,
		center.y() - c,
		center.x() + outerRadius,
		center.y());
	path.quadTo(
		center.x() + c,
		center.y() + c,
		center.x(),
		center.y() + outerRadius);
	path.quadTo(
		center.x() - c,
		center.y() + c,
		center.x() - outerRadius,
		center.y());
	path.quadTo(
		center.x() - c,
		center.y() - c,
		center.x(),
		center.y() - outerRadius);
	path.closeSubpath();
	return path;
}

[[nodiscard]] QString DeletedIndicatorLabel(DeletedIndicator value) {
	switch (value) {
	case DeletedIndicator::TrashBadge:
		return u"Badge Only"_q;
	case DeletedIndicator::DimmedBubble:
		return u"Dimmed Bubble"_q;
	case DeletedIndicator::TrashBadgeAndDimmedBubble:
		return u"Badge & Dimmed Bubble"_q;
	}
	return u"Badge & Dimmed Bubble"_q;
}

[[nodiscard]] int DeletedIndicatorToIndex(DeletedIndicator value) {
	switch (value) {
	case DeletedIndicator::TrashBadge:
		return 0;
	case DeletedIndicator::DimmedBubble:
		return 1;
	case DeletedIndicator::TrashBadgeAndDimmedBubble:
		return 2;
	}
	return 2;
}

[[nodiscard]] DeletedIndicator IndexToDeletedIndicator(int index) {
	switch (index) {
	case 0:
		return DeletedIndicator::TrashBadge;
	case 1:
		return DeletedIndicator::DimmedBubble;
	default:
		return DeletedIndicator::TrashBadgeAndDimmedBubble;
	}
}

struct DoubleClickOption {
	DoubleClickAction action;
	const char *label;
};

constexpr DoubleClickOption kDoubleClickOptions[] = {
	{ DoubleClickAction::UpstreamDefault, "Default" },
	{ DoubleClickAction::Reply, "Reply" },
	{ DoubleClickAction::QuickReact, "Quick React" },
	{ DoubleClickAction::EditOrReply, "Edit Own / Reply" },
	{ DoubleClickAction::CopyText, "Copy Text" },
	{ DoubleClickAction::RepeatMessage, "Repeat (+1)" },
	{ DoubleClickAction::TranslateAi, "Translate (Spark AI)" },
	{ DoubleClickAction::BookmarkLocally, "Bookmark Locally ★" },
	{ DoubleClickAction::Disabled, "Disabled" },
};

[[nodiscard]] QString DoubleClickActionLabel(DoubleClickAction action) {
	for (const auto &option : kDoubleClickOptions) {
		if (option.action == action) {
			return QString::fromUtf8(option.label);
		}
	}
	return u"Default"_q;
}

struct BackdropMaterialOption {
	WindowBackdropMaterial value;
	const char *label;
};

constexpr BackdropMaterialOption kBackdropMaterialOptions[] = {
	{ WindowBackdropMaterial::Default, "Default" },
	{ WindowBackdropMaterial::Mica, "Mica" },
	{ WindowBackdropMaterial::Acrylic, "Acrylic" },
	{ WindowBackdropMaterial::MicaAlt, "Mica Alt" },
};

[[nodiscard]] QString BackdropMaterialLabel(WindowBackdropMaterial value) {
	for (const auto &option : kBackdropMaterialOptions) {
		if (option.value == value) {
			return QString::fromUtf8(option.label);
		}
	}
	return u"Default"_q;
}

struct DownloadPresetOption {
	DownloadSpeedPreset value;
	const char *label;
};

constexpr DownloadPresetOption kDownloadPresetOptions[] = {
	{ DownloadSpeedPreset::Standard, "Standard (8 sessions)" },
	{ DownloadSpeedPreset::Fast, "Fast (12 sessions)" },
	{ DownloadSpeedPreset::Turbo, "Turbo (16 sessions)" },
};

[[nodiscard]] QString DownloadPresetLabel(DownloadSpeedPreset value) {
	for (const auto &option : kDownloadPresetOptions) {
		if (option.value == value) {
			return QString::fromUtf8(option.label);
		}
	}
	return u"Standard (8 sessions)"_q;
}

[[nodiscard]] QString FormatModelQuickLabel(const QString &path) {
	if (path.isEmpty()) {
		return u"None · Missing"_q;
	}
	return QFileInfo(path).fileName();
}

[[nodiscard]] QString ComputeModelStatusOnWorker(
		const QString &configuredPath,
		bool engineReady,
		const QString &engineLoadedPath) {
	if (configuredPath.isEmpty()) {
		return u"None · Missing"_q;
	}
	const auto info = QFileInfo(configuredPath);
	const auto name = info.fileName();
	if (engineReady
		&& (engineLoadedPath.isEmpty()
			|| QFileInfo(engineLoadedPath) == info)) {
		return u"%1 · Loaded"_q.arg(name);
	}
	if (info.exists() && info.isFile()) {
		return u"%1 · On disk"_q.arg(name);
	}
	return u"%1 · Missing"_q.arg(name);
}

void PrepareModelDialogStartDir(const QString &currentModelPath) {
	if (!currentModelPath.isEmpty()) {
		const auto parentDir = QFileInfo(currentModelPath).dir();
		if (parentDir.exists()) {
			cSetDialogLastPath(parentDir.absolutePath());
			return;
		}
	}
	const auto packagedDir = QDir(cExeDir()).filePath(
		u"spark_runtime/models"_q);
	if (QDir(packagedDir).exists()) {
		cSetDialogLastPath(QDir(packagedDir).absolutePath());
		return;
	}
	const auto appModelsDir = QDir(SparkSettings::appDataDir()).filePath(
		u"models"_q);
	if (QDir(appModelsDir).exists()) {
		cSetDialogLastPath(QDir(appModelsDir).absolutePath());
	}
}

void BuildSparkSettingsContent(
		not_null<::Ui::VerticalLayout*> container,
		Window::SessionController *controller,
		AccountId accountId) {
	const auto effectiveAccountId = accountId
		? accountId
		: controller
		? static_cast<AccountId>(controller->session().userId().bare)
		: AccountId(0);

	const auto weakContainer = base::make_weak(container.get());
	const auto weakController = base::make_weak(controller);

	const auto mainChanges = container->lifetime().make_state<
		rpl::event_stream<QString>
	>();
	SparkSettings::changes(
	) | rpl::on_next([=](QString key) {
		crl::on_main(weakContainer, [=, key = std::move(key)] {
			mainChanges->fire_copy(key);
		});
	}, container->lifetime());

	MediaRadar::ensureLoaded();
	MediaRadar::radarChanged(
	) | rpl::on_next([=] {
		crl::on_main(weakContainer, [=] {
			mainChanges->fire_copy(u"mediaRadar"_q);
		});
	}, container->lifetime());

	if (controller != nullptr) {
		PowerTools::ensureLoaded();
	}

	const auto addBoolToggle = [&](
			const QString &title,
			const QString &settingKey,
			const style::icon *icon,
			Fn<bool()> read,
			Fn<void(bool)> write) {
		auto stateProducer = rpl::single(
			read()
		) | rpl::then(
			mainChanges->events(
			) | rpl::filter([=](const QString &changed) {
				return settingKey.isEmpty() || changed == settingKey;
			}) | rpl::map([=] {
				return read();
			})
		) | rpl::distinct_until_changed();

		const auto &st = icon ? st::settingsButton : st::settingsButtonNoIcon;
		const auto button = ::Settings::AddButtonWithIcon(
			container,
			rpl::single(title),
			st,
			{ icon });
		button->toggleOn(std::move(stateProducer));
		button->toggledChanges(
		) | rpl::filter([=](bool value) {
			return value != read();
		}) | rpl::on_next([=](bool value) {
			write(value);
		}, button->lifetime());
		return button;
	};

	const auto addGhostToggle = [&](
			const QString &title,
			GhostSubMode mode,
			const style::icon *icon) {
		const auto read = [=] {
			return SparkSettings::ghostEnabled(mode);
		};
		const auto write = [=](bool enabled) {
			auto mask = SparkSettings::ghostSubModes();
			ghostSet(mask, mode, enabled);
			SparkSettings::setGhostSubModes(mask);
			if (enabled
				&& mode == GhostSubMode::OnlineStatus
				&& effectiveAccountId != 0
				&& hasHost(effectiveAccountId)) {
				host(effectiveAccountId).sendAccountUpdateStatus(true);
			}
		};
		return addBoolToggle(
			title,
			u"ghostSubModes"_q,
			icon,
			read,
			write);
	};

	::Ui::AddSkip(container);
	::Ui::AddSubsectionTitle(
		container,
		rpl::single(u"Ghost Mode & Stealth"_q));

	addGhostToggle(
		u"Do Not Send Read Receipts"_q,
		GhostSubMode::ReadReceipts,
		&st::menuIconMarkRead);
	addGhostToggle(
		u"Story Stealth Mode"_q,
		GhostSubMode::Stories,
		&st::menuIconStealth);
	addGhostToggle(
		u"Hide Typing & Upload Progress"_q,
		GhostSubMode::TypingActions,
		&st::menuIconEdit);
	addGhostToggle(
		u"Always Appear Offline"_q,
		GhostSubMode::OnlineStatus,
		&st::menuIconUserHide);
	addBoolToggle(
		u"Send Real Read Receipt on Reply"_q,
		u"sendReadOnOutgoing"_q,
		&st::menuIconReply,
		[] { return SparkSettings::sendReadOnOutgoing(); },
		[](bool v) { SparkSettings::setSendReadOnOutgoing(v); });

	::Ui::AddSkip(container);
	::Ui::AddDividerText(
		container,
		rpl::single(
			u"Suppresses outbound read watermarks, story views, typing/upload "
			u"indicators, and online status packets while keeping local unread "
			u"counters accurate. Per-chat ghost overrides take precedence."_q));

	::Ui::AddSkip(container);
	::Ui::AddSubsectionTitle(
		container,
		rpl::single(u"Anti-Delete & Archive"_q));

	addBoolToggle(
		u"Keep Self-Deleted Messages Locally"_q,
		u"saveSelfDeleted"_q,
		&st::menuIconDelete,
		[] { return SparkSettings::saveSelfDeleted(); },
		[](bool v) { SparkSettings::setSaveSelfDeleted(v); });
	addBoolToggle(
		u"Retain Expired Self-Destructing Messages"_q,
		u"saveTtlExpiredMessages"_q,
		&st::menuIconTTL,
		[] { return SparkSettings::saveTtlExpiredMessages(); },
		[](bool v) { SparkSettings::setSaveTtlExpiredMessages(v); });

	{
		auto indicatorLabel = rpl::single(
			DeletedIndicatorLabel(SparkSettings::deletedIndicator())
		) | rpl::then(
			mainChanges->events(
			) | rpl::filter([](const QString &key) {
				return key == u"deletedIndicator"_q;
			}) | rpl::map([] {
				return DeletedIndicatorLabel(SparkSettings::deletedIndicator());
			})
		) | rpl::distinct_until_changed();

		::Settings::AddButtonWithLabel(
			container,
			rpl::single(u"Deleted Message Indicator"_q),
			std::move(indicatorLabel),
			st::settingsButton,
			{ &st::menuIconInfo }
		)->setClickedCallback([=] {
			ShowSparkLayerBox(
				weakController.get(),
				weakContainer.get(),
				Box([=](not_null<::Ui::GenericBox*> box) {
					const auto options = std::vector<QString>{
						u"Badge Only"_q,
						u"Dimmed Bubble"_q,
						u"Badge & Dimmed Bubble"_q,
					};
					::SingleChoiceBox(box, {
						.title = rpl::single(u"Deleted Message Indicator"_q),
						.options = options,
						.initialSelection = DeletedIndicatorToIndex(
							SparkSettings::deletedIndicator()),
						.callback = [=](int index) {
							SparkSettings::setDeletedIndicator(
								IndexToDeletedIndicator(index));
							if (weakController) {
								weakController->widget()->update();
							}
						},
					});
				}));
		});
	}

	{
		container->add(
			object_ptr<::Ui::FlatLabel>(
				container,
				u"Deleted Bubble Opacity"_q,
				st::settingsExperimentalTitle),
			st::settingsExperimentalTitlePadding);

		auto sliderWithLabel = ::Settings::MakeSliderWithLabel(
			container,
			st::settingsScale,
			st::settingsScaleLabel,
			st::normalFont->spacew * 2,
			st::settingsScaleLabel.style.font->width(u"100%"_q),
			true);
		container->add(
			std::move(sliderWithLabel.widget),
			st::settingsBigScalePadding);
		const auto slider = sliderWithLabel.slider;
		const auto label = sliderWithLabel.label;
		constexpr auto kMinOpacity = 10;
		constexpr auto kMaxOpacity = 100;
		constexpr auto kOpacityCount = (kMaxOpacity - kMinOpacity) + 1;

		const auto currentPercent = std::clamp(
			int(base::SafeRound(SparkSettings::deletedBubbleOpacity() * 100.)),
			kMinOpacity,
			kMaxOpacity);
		label->setText(u"%1%"_q.arg(currentPercent));

		slider->setPseudoDiscrete(
			kOpacityCount,
			[](int index) { return kMinOpacity + index; },
			currentPercent,
			[=](int percent) {
				label->setText(u"%1%"_q.arg(percent));
			},
			[=](int percent) {
				label->setText(u"%1%"_q.arg(percent));
				SparkSettings::setDeletedBubbleOpacity(percent / 100.);
				if (weakController) {
					weakController->widget()->update();
				}
			});

		mainChanges->events(
		) | rpl::filter([](const QString &key) {
			return key == u"deletedBubbleOpacity"_q;
		}) | rpl::on_next([=] {
			if (slider->isChanging()) {
				return;
			}
			const auto pct = std::clamp(
				int(base::SafeRound(
					SparkSettings::deletedBubbleOpacity() * 100.)),
				kMinOpacity,
				kMaxOpacity);
			label->setText(u"%1%"_q.arg(pct));
			slider->setValue(
				(pct - kMinOpacity) / float64(kOpacityCount - 1));
		}, slider->lifetime());
	}

	addBoolToggle(
		u"Encrypted Local Archive (SQLCipher)"_q,
		u"encryptedArchive"_q,
		&st::menuIconLock,
		[] { return SparkSettings::encryptedArchive(); },
		[](bool v) { SparkSettings::setEncryptedArchive(v); });

	::Ui::AddSkip(container);
	::Ui::AddDividerText(
		container,
		rpl::single(
			u"Retains deleted and edited messages received by this client in "
			u"a local SQLCipher database. Open \"Edit & Delete History\" from "
			u"any message menu to inspect revisions."_q));

	::Ui::AddSkip(container);
	::Ui::AddSubsectionTitle(
		container,
		rpl::single(u"Appearance & Interface Customization"_q));

	{
		container->add(
			object_ptr<::Ui::FlatLabel>(
				container,
				u"Message Bubble Corner Radius"_q,
				st::settingsExperimentalTitle),
			st::settingsExperimentalTitlePadding);

		auto sliderWithLabel = ::Settings::MakeSliderWithLabel(
			container,
			st::settingsScale,
			st::settingsScaleLabel,
			st::normalFont->spacew * 2,
			st::settingsScaleLabel.style.font->width(u"24 px"_q),
			true);
		container->add(
			std::move(sliderWithLabel.widget),
			st::settingsBigScalePadding);
		const auto slider = sliderWithLabel.slider;
		const auto label = sliderWithLabel.label;
		constexpr auto kRadiusCount = (kMaxBubbleRadius - kMinBubbleRadius) + 1;

		const auto initialRadius = std::clamp(
			SparkSettings::bubbleCornerRadius(),
			kMinBubbleRadius,
			kMaxBubbleRadius);
		label->setText(u"%1 px"_q.arg(initialRadius));

		slider->setPseudoDiscrete(
			kRadiusCount,
			[](int index) { return kMinBubbleRadius + index; },
			initialRadius,
			[=](int radius) {
				label->setText(u"%1 px"_q.arg(radius));
			},
			[=](int radius) {
				label->setText(u"%1 px"_q.arg(radius));
				SparkSettings::setBubbleCornerRadius(radius);
			});

		mainChanges->events(
		) | rpl::filter([](const QString &key) {
			return key == u"bubbleCornerRadius"_q;
		}) | rpl::on_next([=] {
			if (slider->isChanging()) {
				return;
			}
			const auto radius = std::clamp(
				SparkSettings::bubbleCornerRadius(),
				kMinBubbleRadius,
				kMaxBubbleRadius);
			label->setText(u"%1 px"_q.arg(radius));
			slider->setValue(
				(radius - kMinBubbleRadius) / float64(kRadiusCount - 1));
		}, slider->lifetime());

		::Settings::AddButtonWithIcon(
			container,
			rpl::single(u"Reset Bubble Radius to Default (17 px)"_q),
			st::settingsButtonLight,
			{ &st::menuIconRestore }
		)->setClickedCallback([] {
			SparkSettings::setBubbleCornerRadius(kDefaultBubbleRadius);
		});
	}

	addBoolToggle(
		u"Hide Stories Shelf"_q,
		u"hideStoriesShelf"_q,
		&st::menuIconStoriesArchiveSection,
		[] { return SparkSettings::hideStoriesShelf(); },
		[](bool v) { SparkSettings::setHideStoriesShelf(v); });
	addBoolToggle(
		u"Hide Folder Unread Badges"_q,
		u"hideFolderUnreadBadges"_q,
		&st::menuIconMarkUnread,
		[] { return SparkSettings::hideFolderUnreadBadges(); },
		[](bool v) { SparkSettings::setHideFolderUnreadBadges(v); });
	addBoolToggle(
		u"Hide \"All Chats\" Folder Tab"_q,
		u"hideAllChatsTab"_q,
		&st::menuIconChats,
		[] { return SparkSettings::hideAllChatsTab(); },
		[](bool v) { SparkSettings::setHideAllChatsTab(v); });
	addBoolToggle(
		u"Hide Sponsored Messages"_q,
		u"hideSponsoredMessages"_q,
		&st::menuIconBlock,
		[] { return SparkSettings::hideSponsoredMessages(); },
		[](bool v) { SparkSettings::setHideSponsoredMessages(v); });
	addBoolToggle(
		u"Hide Similar Channels"_q,
		u"hideSimilarChannels"_q,
		&st::menuIconChannel,
		[] { return SparkSettings::hideSimilarChannels(); },
		[](bool v) { SparkSettings::setHideSimilarChannels(v); });
	addBoolToggle(
		u"Hide Message Reaction Pills"_q,
		u"hideMessageReactions"_q,
		&st::menuIconReactions,
		[] { return SparkSettings::hideMessageReactions(); },
		[](bool v) { SparkSettings::setHideMessageReactions(v); });
	addBoolToggle(
		u"Center Chat Header Title"_q,
		u"centerChatTitle"_q,
		&st::menuIconCustomize,
		[] { return SparkSettings::centerChatTitle(); },
		[](bool v) { SparkSettings::setCenterChatTitle(v); });
	addBoolToggle(
		u"Show Peer ID, DC & Reg. Date in Profiles"_q,
		u"showProfilePeerIdAndDc"_q,
		&st::menuIconInfo,
		[] { return SparkSettings::showProfilePeerIdAndDc(); },
		[](bool v) { SparkSettings::setShowProfilePeerIdAndDc(v); });
	addBoolToggle(
		u"Send Media Uncompressed by Default"_q,
		u"sendMediaUncompressedByDefault"_q,
		&st::menuIconQualityHigh,
		[] { return SparkSettings::sendMediaUncompressedByDefault(); },
		[](bool v) { SparkSettings::setSendMediaUncompressedByDefault(v); });
	addBoolToggle(
		u"Confirm Before Sending Stickers & GIFs"_q,
		u"confirmStickerGifSend"_q,
		&st::menuIconStickers,
		[] { return SparkSettings::confirmStickerGifSend(); },
		[](bool v) { SparkSettings::setConfirmStickerGifSend(v); });

	{
		const auto localActionChanged = container->lifetime().make_state<
			rpl::event_stream<>
		>();
		auto actionLabel = rpl::single(
			DoubleClickActionLabel(PowerTools::doubleClickAction())
		) | rpl::then(
			rpl::merge(
				mainChanges->events() | rpl::map_to(rpl::empty),
				localActionChanged->events()
			) | rpl::map([] {
				return DoubleClickActionLabel(PowerTools::doubleClickAction());
			})
		) | rpl::distinct_until_changed();

		const auto button = ::Settings::AddButtonWithLabel(
			container,
			rpl::single(u"Double-Click Message Action"_q),
			std::move(actionLabel),
			st::settingsButton,
			{ &st::menuIconSelect });
		const auto menu = button->lifetime().make_state<
			base::unique_qptr<::Ui::PopupMenu>
		>();
		button->setClickedCallback([=] {
			*menu = base::make_unique_q<::Ui::PopupMenu>(
				button,
				st::popupMenuWithIcons);
			const auto current = PowerTools::doubleClickAction();
			for (const auto &option : kDoubleClickOptions) {
				const auto actionValue = option.action;
				const auto text = QString::fromUtf8(option.label);
				(*menu)->addAction(
					text,
					[=] {
						PowerTools::setDoubleClickAction(actionValue);
						localActionChanged->fire({});
					},
					(actionValue == current) ? &st::menuIconMarkRead : nullptr);
			}
			(*menu)->popup(QCursor::pos());
		});
	}

	addBoolToggle(
		u"Top-Center Desktop Notifications"_q,
		QString(),
		&st::menuIconNotifications,
		[] { return PowerTools::topCenterNotifications(); },
		[](bool v) { PowerTools::setTopCenterNotifications(v); });
	addBoolToggle(
		u"Expanded Multi-Account Limit (up to 24)"_q,
		QString(),
		&st::menuIconAddAccount,
		[] { return PowerTools::expandedAccountLimit(); },
		[](bool v) { PowerTools::setExpandedAccountLimit(v); });

	{
		const auto localMaterialChanged = container->lifetime().make_state<
			rpl::event_stream<>
		>();
		auto materialLabel = rpl::single(
			BackdropMaterialLabel(MediaRadar::windowBackdropMaterial())
		) | rpl::then(
			rpl::merge(
				mainChanges->events() | rpl::map_to(rpl::empty),
				localMaterialChanged->events()
			) | rpl::map([] {
				return BackdropMaterialLabel(
					MediaRadar::windowBackdropMaterial());
			})
		) | rpl::distinct_until_changed();

		const auto button = ::Settings::AddButtonWithLabel(
			container,
			rpl::single(u"Windows 11 Backdrop Material"_q),
			std::move(materialLabel),
			st::settingsButton,
			{ &st::menuIconCustomize });
		const auto menu = button->lifetime().make_state<
			base::unique_qptr<::Ui::PopupMenu>
		>();
		button->setClickedCallback([=] {
			*menu = base::make_unique_q<::Ui::PopupMenu>(
				button,
				st::popupMenuWithIcons);
			const auto current = MediaRadar::windowBackdropMaterial();
			for (const auto &option : kBackdropMaterialOptions) {
				const auto materialValue = option.value;
				const auto text = QString::fromUtf8(option.label);
				(*menu)->addAction(
					text,
					[=] {
						MediaRadar::setWindowBackdropMaterial(materialValue);
						localMaterialChanged->fire({});
					},
					(materialValue == current)
						? &st::menuIconMarkRead
						: nullptr);
			}
			(*menu)->popup(QCursor::pos());
		});
	}

	if (controller != nullptr) {
		::Settings::AddButtonWithIcon(
			container,
			rpl::single(u"Window Backdrop & Monospace Font..."_q),
			st::settingsButton,
			{ &st::menuIconFont }
		)->setClickedCallback([=] {
			if (const auto strong = weakController.get()) {
				ShowAppearanceMaterialAndMonoBox(strong);
			}
		});

		::Settings::AddButtonWithIcon(
			container,
			rpl::single(u"Tile Chat Windows (2-Pane Split)"_q),
			st::settingsButton,
			{ &st::menuIconNewWindow }
		)->setClickedCallback([=] {
			if (const auto strong = weakController.get()) {
				TileSparkWindows(strong, 2);
			}
		});

		::Settings::AddButtonWithIcon(
			container,
			rpl::single(u"Tile Chat Windows (3-Pane Split)"_q),
			st::settingsButton,
			{ &st::menuIconNewWindow }
		)->setClickedCallback([=] {
			if (const auto strong = weakController.get()) {
				TileSparkWindows(strong, 3);
			}
		});
	}

	::Ui::AddSkip(container);
	::Ui::AddDividerText(
		container,
		rpl::single(
			u"Customize chat geometry, folders, profile diagnostics, "
			u"notifications, and composer behavior across all windows."_q));

	addBoolToggle(
		u"Local Visual Premium Star"_q,
		QString(),
		&st::menuIconPremium,
		[] { return PowerTools::localPremiumBadge(); },
		[](bool v) { PowerTools::setLocalPremiumBadge(v); });

	::Ui::AddSkip(container);
	::Ui::AddDividerText(
		container,
		rpl::single(
			u"Displays a visual star next to your own name locally. "
			u"Does not grant server-side Telegram Premium limits."_q));

	::Ui::AddSkip(container);
	::Ui::AddSubsectionTitle(
		container,
		rpl::single(u"Main Drawer Menu Items"_q));

	addBoolToggle(
		u"Hide \"My Profile\""_q,
		QString(),
		&st::menuIconProfile,
		[] { return PowerTools::hideDrawerMyProfile(); },
		[](bool v) { PowerTools::setHideDrawerMyProfile(v); });
	addBoolToggle(
		u"Hide \"New Group\""_q,
		QString(),
		&st::menuIconGroups,
		[] { return PowerTools::hideDrawerNewGroup(); },
		[](bool v) { PowerTools::setHideDrawerNewGroup(v); });
	addBoolToggle(
		u"Hide \"New Channel\""_q,
		QString(),
		&st::menuIconChannel,
		[] { return PowerTools::hideDrawerNewChannel(); },
		[](bool v) { PowerTools::setHideDrawerNewChannel(v); });
	addBoolToggle(
		u"Hide \"Contacts\""_q,
		QString(),
		&st::menuIconUserShow,
		[] { return PowerTools::hideDrawerContacts(); },
		[](bool v) { PowerTools::setHideDrawerContacts(v); });
	addBoolToggle(
		u"Hide \"Calls\""_q,
		QString(),
		&st::menuIconPhone,
		[] { return PowerTools::hideDrawerCalls(); },
		[](bool v) { PowerTools::setHideDrawerCalls(v); });
	addBoolToggle(
		u"Hide \"Saved Messages\""_q,
		QString(),
		&st::menuIconSavedMessages,
		[] { return PowerTools::hideDrawerSavedMessages(); },
		[](bool v) { PowerTools::setHideDrawerSavedMessages(v); });
	addBoolToggle(
		u"Hide \"Night Mode\""_q,
		QString(),
		&st::menuIconNightMode,
		[] { return PowerTools::hideDrawerNightMode(); },
		[](bool v) { PowerTools::setHideDrawerNightMode(v); });

	::Ui::AddSkip(container);
	::Ui::AddDividerText(
		container,
		rpl::single(
			u"Hide selected entries from the left navigation drawer."_q));

	::Ui::AddSkip(container);
	::Ui::AddSubsectionTitle(
		container,
		rpl::single(u"Privacy & Streamer Mode"_q));

	addBoolToggle(
		u"Streamer Mode (Ctrl+Shift+H)"_q,
		u"streamerMode"_q,
		&st::menuIconStartStream,
		[] { return SparkSettings::streamerMode(); },
		[=](bool active) {
			SparkSettings::setStreamerMode(active);
			if (active) {
				AntiDeleteController::instance().purgeAll();
				if (effectiveAccountId != 0 && hasHost(effectiveAccountId)) {
					host(effectiveAccountId).clearDeletedBadges();
				} else {
					host().clearDeletedBadges();
				}
			}
			privacyModeChanged(active);
		});
	addBoolToggle(
		u"Strip Tracking Parameters from URLs"_q,
		u"sanitizeUrls"_q,
		&st::menuIconLink,
		[] { return SparkSettings::sanitizeUrls(); },
		[](bool v) { SparkSettings::setSanitizeUrls(v); });
	addBoolToggle(
		u"Strip Zero-Width Watermarks"_q,
		u"stripZeroWidthWatermarks"_q,
		&st::menuIconClear,
		[] { return SparkSettings::stripZeroWidthWatermarks(); },
		[](bool v) { SparkSettings::setStripZeroWidthWatermarks(v); });

	::Ui::AddSkip(container);
	::Ui::AddDividerText(
		container,
		rpl::single(
			u"Streamer mode masks phone numbers & IDs, covers sensitive "
			u"chat surfaces, and suspends local archive access. Press "
			u"Ctrl+Shift+H at any time to toggle."_q));

	::Ui::AddSkip(container);
	::Ui::AddSubsectionTitle(
		container,
		rpl::single(u"Content & Moderation"_q));

	addBoolToggle(
		u"Allow Local Copy & Save in Protected Chats"_q,
		QString(),
		&st::menuIconCopy,
		[] { return PowerTools::allowLocalCopyInProtectedChats(); },
		[](bool v) { PowerTools::setAllowLocalCopyInProtectedChats(v); });
	addBoolToggle(
		u"Local Sender Shadowban"_q,
		QString(),
		&st::menuIconUserHide,
		[] { return PowerTools::shadowbanEnabled(); },
		[](bool v) { PowerTools::setShadowbanEnabled(v); });
	addBoolToggle(
		u"Local Keyword / Regex Spam Filter"_q,
		QString(),
		&st::menuIconAntispam,
		[] { return PowerTools::spamFilterEnabled(); },
		[](bool v) { PowerTools::setSpamFilterEnabled(v); });

	if (controller != nullptr) {
		::Settings::AddButtonWithIcon(
			container,
			rpl::single(u"Manage Shadowbans & Spam Rules..."_q),
			st::settingsButton,
			{ &st::menuIconManage }
		)->setClickedCallback([=] {
			if (const auto strong = weakController.get()) {
				ShowSpamAndShadowbanBox(strong);
			}
		});

		auto deviceModelLabel = rpl::single(
			Core::App().settings().deviceModel()
		) | rpl::then(
			Core::App().settings().deviceModelChanges()
		) | rpl::distinct_until_changed();

		::Settings::AddButtonWithLabel(
			container,
			rpl::single(u"Session Device Name"_q),
			std::move(deviceModelLabel),
			st::settingsButton,
			{ &st::menuIconDevices }
		)->setClickedCallback([=] {
			if (const auto strong = weakController.get()) {
				ShowDeviceModelBox(strong);
			}
		});
	}

	::Ui::AddSkip(container);
	::Ui::AddDividerText(
		container,
		rpl::single(
			u"Control local protected-chat saving, sender shadowbans, "
			u"keyword/regex spam hiding, and the device name reported for "
			u"this session."_q));

	::Ui::AddSkip(container);
	::Ui::AddSubsectionTitle(
		container,
		rpl::single(u"Radar & Downloads"_q));

	addBoolToggle(
		u"Mention & Keyword Radar"_q,
		u"mediaRadar"_q,
		&st::menuIconNotifications,
		[] { return MediaRadar::radarEnabled(); },
		[](bool v) { MediaRadar::setRadarEnabled(v); });
	addBoolToggle(
		u"Track @Mentions Automatically"_q,
		u"mediaRadar"_q,
		&st::menuIconUsername,
		[] { return MediaRadar::radarTrackMentions(); },
		[](bool v) { MediaRadar::setRadarTrackMentions(v); });
	addBoolToggle(
		u"Live Radar Toast Alerts"_q,
		u"mediaRadar"_q,
		&st::menuIconChatBubble,
		[] { return MediaRadar::radarToastEnabled(); },
		[](bool v) { MediaRadar::setRadarToastEnabled(v); });

	if (controller != nullptr) {
		::Settings::AddButtonWithIcon(
			container,
			rpl::single(u"Open Mention & Keyword Radar Feed..."_q),
			st::settingsButton,
			{ &st::menuIconSearch }
		)->setClickedCallback([=] {
			if (const auto strong = weakController.get()) {
				ShowRadarFeedBox(strong);
			}
		});
	}

	{
		const auto localPresetChanged = container->lifetime().make_state<
			rpl::event_stream<>
		>();
		auto presetLabel = rpl::single(
			DownloadPresetLabel(MediaRadar::downloadSpeedPreset())
		) | rpl::then(
			rpl::merge(
				mainChanges->events() | rpl::map_to(rpl::empty),
				localPresetChanged->events()
			) | rpl::map([] {
				return DownloadPresetLabel(MediaRadar::downloadSpeedPreset());
			})
		) | rpl::distinct_until_changed();

		const auto button = ::Settings::AddButtonWithLabel(
			container,
			rpl::single(u"Parallel Download Concurrency"_q),
			std::move(presetLabel),
			st::settingsButton,
			{ &st::menuIconDownload });
		const auto menu = button->lifetime().make_state<
			base::unique_qptr<::Ui::PopupMenu>
		>();
		button->setClickedCallback([=] {
			*menu = base::make_unique_q<::Ui::PopupMenu>(
				button,
				st::popupMenuWithIcons);
			const auto current = MediaRadar::downloadSpeedPreset();
			for (const auto &option : kDownloadPresetOptions) {
				const auto presetValue = option.value;
				const auto text = QString::fromUtf8(option.label);
				(*menu)->addAction(
					text,
					[=] {
						MediaRadar::setDownloadSpeedPreset(presetValue);
						localPresetChanged->fire({});
					},
					(presetValue == current)
						? &st::menuIconMarkRead
						: nullptr);
			}
			(*menu)->popup(QCursor::pos());
		});
	}

	::Ui::AddSkip(container);
	::Ui::AddDividerText(
		container,
		rpl::single(
			u"Increases local MTProto media session ramp-up "
			u"(128 KB CDN-verified chunks). Server-side bandwidth limits "
			u"still apply."_q));

	::Ui::AddSkip(container);
	::Ui::AddSubsectionTitle(
		container,
		rpl::single(u"Local AI & Models"_q));

	const auto llmStatus = container->lifetime().make_state<
		rpl::variable<QString>
	>(FormatModelQuickLabel(SparkSettings::llmModelPath()));
	const auto whisperStatus = container->lifetime().make_state<
		rpl::variable<QString>
	>(FormatModelQuickLabel(SparkSettings::whisperModelPath()));
	const auto embeddingStatus = container->lifetime().make_state<
		rpl::variable<QString>
	>(FormatModelQuickLabel(SparkSettings::embeddingModelPath()));

	const auto refreshAllModelStatusesAsync = [=] {
		const auto llmPath = SparkSettings::llmModelPath();
		const auto whisperPath = SparkSettings::whisperModelPath();
		const auto embPath = SparkSettings::embeddingModelPath();
		crl::async([weakContainer, llmStatus, whisperStatus, embeddingStatus, llmPath, whisperPath, embPath] {
			auto llmLabel = ComputeModelStatusOnWorker(
				llmPath,
				LlamaEngine::instance().ready(),
				LlamaEngine::instance().loadedModelPath());
			auto whisperLabel = ComputeModelStatusOnWorker(
				whisperPath,
				WhisperEngine::instance().ready(),
				WhisperEngine::instance().loadedModelPath());
			auto embLabel = ComputeModelStatusOnWorker(
				embPath,
				EmbeddingEngine::instance().ready(),
				EmbeddingEngine::instance().loadedModelPath());
			crl::on_main(weakContainer, [
					llmStatus,
					whisperStatus,
					embeddingStatus,
					llmLabel = std::move(llmLabel),
					whisperLabel = std::move(whisperLabel),
					embLabel = std::move(embLabel)] {
				*llmStatus = llmLabel;
				*whisperStatus = whisperLabel;
				*embeddingStatus = embLabel;
			});
		});
	};
	refreshAllModelStatusesAsync();

	const auto reloadLlmAsync = [=](const QString &path, bool showToastOnDone) {
		const auto fileName = path.isEmpty()
			? u"LLM model"_q
			: QFileInfo(path).fileName();
		*llmStatus = u"%1 · Loading…"_q.arg(fileName);
		crl::async([weakContainer, weakController, llmStatus, path, fileName, showToastOnDone] {
			LlamaEngine::instance().unload();
			const auto ok = !path.isEmpty()
				&& QFileInfo::exists(path)
				&& LlamaEngine::instance().loadModel(path);
			auto status = ComputeModelStatusOnWorker(
				path,
				LlamaEngine::instance().ready(),
				LlamaEngine::instance().loadedModelPath());
			crl::on_main(weakContainer, [
					weakContainer,
					weakController,
					llmStatus,
					ok,
					fileName,
					showToastOnDone,
					status = std::move(status)] {
				*llmStatus = status;
				if (showToastOnDone) {
					ShowSparkToast(
						weakController.get(),
						weakContainer.get(),
						ok
							? u"Loaded LLM model: %1"_q.arg(fileName)
							: u"Saved LLM path (%1)"_q.arg(status));
				}
			});
		});
	};

	const auto reloadWhisperAsync = [=](
			const QString &path,
			bool showToastOnDone) {
		const auto fileName = path.isEmpty()
			? u"Whisper model"_q
			: QFileInfo(path).fileName();
		*whisperStatus = u"%1 · Loading…"_q.arg(fileName);
		crl::async([weakContainer, weakController, whisperStatus, path, fileName, showToastOnDone] {
			WhisperEngine::instance().unload();
			const auto ok = !path.isEmpty()
				&& QFileInfo::exists(path)
				&& WhisperEngine::instance().loadModel(path);
			auto status = ComputeModelStatusOnWorker(
				path,
				WhisperEngine::instance().ready(),
				WhisperEngine::instance().loadedModelPath());
			crl::on_main(weakContainer, [
					weakContainer,
					weakController,
					whisperStatus,
					ok,
					fileName,
					showToastOnDone,
					status = std::move(status)] {
				*whisperStatus = status;
				if (showToastOnDone) {
					ShowSparkToast(
						weakController.get(),
						weakContainer.get(),
						ok
							? u"Loaded Whisper model: %1"_q.arg(fileName)
							: u"Saved Whisper path (%1)"_q.arg(status));
				}
			});
		});
	};

	const auto reloadEmbeddingAsync = [=](
			const QString &path,
			bool showToastOnDone) {
		const auto fileName = path.isEmpty()
			? u"Embedding model"_q
			: QFileInfo(path).fileName();
		*embeddingStatus = u"%1 · Loading…"_q.arg(fileName);
		crl::async([weakContainer, weakController, embeddingStatus, path, fileName, showToastOnDone] {
			EmbeddingEngine::instance().unload();
			const auto ok = !path.isEmpty()
				&& QFileInfo::exists(path)
				&& EmbeddingEngine::instance().loadModel(path);
			auto status = ComputeModelStatusOnWorker(
				path,
				EmbeddingEngine::instance().ready(),
				EmbeddingEngine::instance().loadedModelPath());
			crl::on_main(weakContainer, [
					weakContainer,
					weakController,
					embeddingStatus,
					ok,
					fileName,
					showToastOnDone,
					status = std::move(status)] {
				*embeddingStatus = status;
				if (showToastOnDone) {
					ShowSparkToast(
						weakController.get(),
						weakContainer.get(),
						ok
							? u"Loaded ONNX embeddings: %1"_q.arg(fileName)
							: u"Saved embeddings path (%1)"_q.arg(status));
				}
			});
		});
	};

	::Settings::AddButtonWithLabel(
		container,
		rpl::single(u"LLM Model (GGUF)"_q),
		llmStatus->value(),
		st::settingsButton,
		{ &st::menuIconBot }
	)->setClickedCallback([=] {
		PrepareModelDialogStartDir(SparkSettings::llmModelPath());
		::FileDialog::GetOpenPath(
			QPointer<QWidget>(container.get()),
			u"Choose Local GGUF Language Model"_q,
			u"GGUF Models (*.gguf);;All Files (*.*)"_q,
			crl::guard(container.get(), [=](::FileDialog::OpenResult &&result) {
				if (result.paths.isEmpty() || result.paths.front().isEmpty()) {
					return;
				}
				const auto chosen = result.paths.front();
				SparkSettings::setLlmModelPath(chosen);
				reloadLlmAsync(chosen, true);
			}));
	});

	::Settings::AddButtonWithLabel(
		container,
		rpl::single(u"Whisper Voice Model (BIN)"_q),
		whisperStatus->value(),
		st::settingsButton,
		{ &st::menuIconUnmute }
	)->setClickedCallback([=] {
		PrepareModelDialogStartDir(SparkSettings::whisperModelPath());
		::FileDialog::GetOpenPath(
			QPointer<QWidget>(container.get()),
			u"Choose Local Whisper Model"_q,
			u"Whisper Models (*.bin);;All Files (*.*)"_q,
			crl::guard(container.get(), [=](::FileDialog::OpenResult &&result) {
				if (result.paths.isEmpty() || result.paths.front().isEmpty()) {
					return;
				}
				const auto chosen = result.paths.front();
				SparkSettings::setWhisperModelPath(chosen);
				reloadWhisperAsync(chosen, true);
			}));
	});

	::Settings::AddButtonWithLabel(
		container,
		rpl::single(u"Embeddings Model (ONNX)"_q),
		embeddingStatus->value(),
		st::settingsButton,
		{ &st::menuIconSearch }
	)->setClickedCallback([=] {
		PrepareModelDialogStartDir(SparkSettings::embeddingModelPath());
		::FileDialog::GetOpenPath(
			QPointer<QWidget>(container.get()),
			u"Choose Local ONNX Embeddings Model"_q,
			u"ONNX Models (*.onnx);;All Files (*.*)"_q,
			crl::guard(container.get(), [=](::FileDialog::OpenResult &&result) {
				if (result.paths.isEmpty() || result.paths.front().isEmpty()) {
					return;
				}
				const auto chosen = result.paths.front();
				SparkSettings::setEmbeddingModelPath(chosen);
				reloadEmbeddingAsync(chosen, true);
			}));
	});

	::Settings::AddButtonWithIcon(
		container,
		rpl::single(u"Reset AI Models to Packaged Defaults"_q),
		st::settingsButtonLight,
		{ &st::menuIconRestore }
	)->setClickedCallback([=] {
		const auto defLlm = SparkSettings::defaultLlmModelPath();
		const auto defWhisper = SparkSettings::defaultWhisperModelPath();
		const auto defEmb = SparkSettings::defaultEmbeddingModelPath();
		SparkSettings::setLlmModelPath(defLlm);
		SparkSettings::setWhisperModelPath(defWhisper);
		SparkSettings::setEmbeddingModelPath(defEmb);

		*llmStatus = u"%1 · Loading…"_q.arg(QFileInfo(defLlm).fileName());
		*whisperStatus = u"%1 · Loading…"_q.arg(
			QFileInfo(defWhisper).fileName());
		*embeddingStatus = u"%1 · Loading…"_q.arg(
			QFileInfo(defEmb).fileName());

		crl::async([weakContainer, weakController, llmStatus, whisperStatus, embeddingStatus, defLlm, defWhisper, defEmb] {
			LlamaEngine::instance().unload();
			if (QFileInfo::exists(defLlm)) {
				const auto loaded = LlamaEngine::instance().loadModel(defLlm);
				if (!loaded) {
					LlamaEngine::instance().unload();
				}
			}
			WhisperEngine::instance().unload();
			if (QFileInfo::exists(defWhisper)) {
				const auto loaded = WhisperEngine::instance().loadModel(
					defWhisper);
				if (!loaded) {
					WhisperEngine::instance().unload();
				}
			}
			EmbeddingEngine::instance().unload();
			if (QFileInfo::exists(defEmb)) {
				const auto loaded = EmbeddingEngine::instance().loadModel(
					defEmb);
				if (!loaded) {
					EmbeddingEngine::instance().unload();
				}
			}

			auto llmLabel = ComputeModelStatusOnWorker(
				defLlm,
				LlamaEngine::instance().ready(),
				LlamaEngine::instance().loadedModelPath());
			auto whisperLabel = ComputeModelStatusOnWorker(
				defWhisper,
				WhisperEngine::instance().ready(),
				WhisperEngine::instance().loadedModelPath());
			auto embLabel = ComputeModelStatusOnWorker(
				defEmb,
				EmbeddingEngine::instance().ready(),
				EmbeddingEngine::instance().loadedModelPath());

			crl::on_main(weakContainer, [
					weakContainer,
					weakController,
					llmStatus,
					whisperStatus,
					embeddingStatus,
					llmLabel = std::move(llmLabel),
					whisperLabel = std::move(whisperLabel),
					embLabel = std::move(embLabel)] {
				*llmStatus = llmLabel;
				*whisperStatus = whisperLabel;
				*embeddingStatus = embLabel;
				ShowSparkToast(
					weakController.get(),
					weakContainer.get(),
					u"AI models reset to packaged defaults."_q);
			});
		});
	});

	{
		auto langLabel = rpl::single(
			SparkSettings::aiTargetLanguage()
		) | rpl::then(
			mainChanges->events(
			) | rpl::filter([](const QString &key) {
				return key == u"aiTargetLanguage"_q;
			}) | rpl::map([] {
				return SparkSettings::aiTargetLanguage();
			})
		) | rpl::distinct_until_changed();

		::Settings::AddButtonWithLabel(
			container,
			rpl::single(u"Default Target Language"_q),
			std::move(langLabel),
			st::settingsButton,
			{ &st::menuIconTranslate }
		)->setClickedCallback([=] {
			ShowSparkLayerBox(
				weakController.get(),
				weakContainer.get(),
				Box([=](not_null<::Ui::GenericBox*> box) {
					auto languages = std::vector<QString>{
						u"Russian"_q,
						u"English"_q,
						u"German"_q,
						u"Spanish"_q,
						u"French"_q,
						u"Chinese"_q,
						u"Ukrainian"_q,
						u"Arabic"_q,
						u"Italian"_q,
						u"Portuguese"_q,
						u"Japanese"_q,
						u"Korean"_q,
						u"Turkish"_q,
					};
					const auto current = SparkSettings::aiTargetLanguage();
					auto selected = 0;
					const auto it = std::find(
						languages.begin(),
						languages.end(),
						current);
					if (it != languages.end()) {
						selected = int(std::distance(languages.begin(), it));
					} else if (!current.isEmpty()) {
						selected = int(languages.size());
						languages.push_back(current);
					}
					::SingleChoiceBox(box, {
						.title = rpl::single(u"Default Target Language"_q),
						.options = languages,
						.initialSelection = selected,
						.callback = [=](int idx) {
							if (idx >= 0 && idx < int(languages.size())) {
								SparkSettings::setAiTargetLanguage(
									languages[idx]);
							}
						},
					});
				}));
		});
	}

	addBoolToggle(
		u"Local Voice Transcription (Whisper)"_q,
		u"voiceTranscriptionEnabled"_q,
		&st::menuIconDiscussion,
		[] { return SparkSettings::voiceTranscriptionEnabled(); },
		[](bool v) { SparkSettings::setVoiceTranscriptionEnabled(v); });
	addBoolToggle(
		u"Semantic Message Search"_q,
		u"semanticSearchEnabled"_q,
		&st::menuIconSearch,
		[] { return SparkSettings::semanticSearchEnabled(); },
		[](bool v) { SparkSettings::setSemanticSearchEnabled(v); });

	{
		container->add(
			object_ptr<::Ui::FlatLabel>(
				container,
				u"CPU Inference Threads"_q,
				st::settingsExperimentalTitle),
			st::settingsExperimentalTitlePadding);

		const auto maxThreads = std::clamp(
			std::max({
				16,
				QThread::idealThreadCount() * 2,
				SparkSettings::llmThreads() }),
			16,
			64);

		auto sliderWithLabel = ::Settings::MakeSliderWithLabel(
			container,
			st::settingsScale,
			st::settingsScaleLabel,
			st::normalFont->spacew * 2,
			st::settingsScaleLabel.style.font->width(u"64"_q),
			true);
		container->add(
			std::move(sliderWithLabel.widget),
			st::settingsBigScalePadding);
		const auto slider = sliderWithLabel.slider;
		const auto label = sliderWithLabel.label;

		const auto initialThreads = std::clamp(
			SparkSettings::llmThreads(),
			1,
			maxThreads);
		label->setText(QString::number(initialThreads));

		slider->setPseudoDiscrete(
			maxThreads,
			[](int index) { return 1 + index; },
			initialThreads,
			[=](int count) {
				label->setText(QString::number(count));
			},
			[=](int count) {
				label->setText(QString::number(count));
				SparkSettings::setLlmThreads(count);
			});

		mainChanges->events(
		) | rpl::filter([](const QString &key) {
			return key == u"llmThreads"_q;
		}) | rpl::on_next([=] {
			if (slider->isChanging()) {
				return;
			}
			const auto count = std::clamp(
				SparkSettings::llmThreads(),
				1,
				maxThreads);
			label->setText(QString::number(count));
			slider->setValue((count - 1) / float64(maxThreads - 1));
		}, slider->lifetime());
	}

	{
		auto ctxLabel = rpl::single(
			u"%1 tokens"_q.arg(SparkSettings::llmContextSize())
		) | rpl::then(
			mainChanges->events(
			) | rpl::filter([](const QString &key) {
				return key == u"llmContextSize"_q;
			}) | rpl::map([] {
				return u"%1 tokens"_q.arg(SparkSettings::llmContextSize());
			})
		) | rpl::distinct_until_changed();

		::Settings::AddButtonWithLabel(
			container,
			rpl::single(u"LLM Context Window"_q),
			std::move(ctxLabel),
			st::settingsButton,
			{ &st::menuIconManage }
		)->setClickedCallback([=] {
			ShowSparkLayerBox(
				weakController.get(),
				weakContainer.get(),
				Box([=](not_null<::Ui::GenericBox*> box) {
					const auto sizes = std::vector<int>{
						512,
						1024,
						2048,
						4096,
						8192,
						16384,
						32768,
					};
					auto labels = std::vector<QString>();
					labels.reserve(sizes.size());
					auto selected = 3;
					const auto current = SparkSettings::llmContextSize();
					for (auto i = 0; i < int(sizes.size()); ++i) {
						labels.push_back(u"%1 tokens"_q.arg(sizes[i]));
						if (sizes[i] == current) {
							selected = i;
						}
					}
					::SingleChoiceBox(box, {
						.title = rpl::single(u"LLM Context Window"_q),
						.options = labels,
						.initialSelection = selected,
						.callback = [=](int idx) {
							if (idx >= 0 && idx < int(sizes.size())) {
								const auto chosenSize = sizes[idx];
								if (chosenSize == SparkSettings::llmContextSize()) {
									return;
								}
								SparkSettings::setLlmContextSize(chosenSize);
								crl::async([weakContainer, reloadLlmAsync] {
									if (LlamaEngine::instance().ready()) {
										const auto path = SparkSettings::llmModelPath();
										crl::on_main(weakContainer, [reloadLlmAsync, path] {
											reloadLlmAsync(path, false);
										});
									}
								});
							}
						},
					});
				}));
		});
	}

	addBoolToggle(
		u"Vulkan GPU Acceleration (LLM & Whisper)"_q,
		u"useVulkan"_q,
		&st::menuIconPowerUsage,
		[] { return SparkSettings::useVulkan(); },
		[=](bool v) {
			SparkSettings::setUseVulkan(v);
			crl::async([weakContainer, reloadLlmAsync] {
				if (LlamaEngine::instance().ready()) {
					const auto path = SparkSettings::llmModelPath();
					crl::on_main(weakContainer, [reloadLlmAsync, path] {
						reloadLlmAsync(path, false);
					});
				}
			});
		});

	addBoolToggle(
		u"DirectML GPU Acceleration (ONNX Embeddings)"_q,
		u"useDirectML"_q,
		&st::menuIconDevices,
		[] { return SparkSettings::useDirectML(); },
		[=](bool v) {
			SparkSettings::setUseDirectML(v);
			crl::async([weakContainer, reloadEmbeddingAsync] {
				if (EmbeddingEngine::instance().ready()) {
					const auto path = SparkSettings::embeddingModelPath();
					crl::on_main(weakContainer, [reloadEmbeddingAsync, path] {
						reloadEmbeddingAsync(path, false);
					});
				}
			});
		});

	::Ui::AddSkip(container);
	::Ui::AddDividerText(
		container,
		rpl::single(
			u"All translation, rewrite, summarization, voice transcription, "
			u"and semantic indexing run 100% locally on your device off the "
			u"UI thread. ONNX embedding models use a sibling tokenizer.json "
			u"when present."_q));

	::Ui::AddSkip(container);
	::Ui::AddSubsectionTitle(
		container,
		rpl::single(u"Plugins & Tools"_q));

	addBoolToggle(
		u"Enable Python Plugins"_q,
		u"pluginsEnabled"_q,
		&st::menuIconExperimental,
		[] { return SparkSettings::pluginsEnabled(); },
		[](bool enabled) {
			SparkSettings::setPluginsEnabled(enabled);
			if (enabled) {
				Plugins::PythonEngine::instance().requestStart();
			} else {
				crl::async([] {
					Plugins::PythonEngine::instance().stop();
				});
			}
		});

	::Settings::AddButtonWithIcon(
		container,
		rpl::single(u"Manage Plugins…"_q),
		st::settingsButton,
		{ &st::menuIconSettings }
	)->setClickedCallback([=] {
		PluginSettingsBox::Show(container, effectiveAccountId);
	});

	if (controller != nullptr) {
		::Settings::AddButtonWithIcon(
			container,
			rpl::single(u"Open Command Palette (Ctrl+K)"_q),
			st::settingsButton,
			{ &st::menuIconSearch }
		)->setClickedCallback([=] {
			if (weakController) {
				CommandPaletteBox::Show(weakController->widget().get());
			}
		});
	}

	::Ui::AddSkip(container);
	::Ui::AddDividerText(
		container,
		rpl::single(
			u"Python plugins run with your local process permissions (not a "
			u"security sandbox). Review plugin source code before trusting."_q));

	if (controller != nullptr) {
		::Ui::AddSkip(container);
		::Ui::AddSubsectionTitle(
			container,
			rpl::single(u"Productivity & Backup"_q));

		::Settings::AddButtonWithIcon(
			container,
			rpl::single(u"Local Bookmarks (★)..."_q),
			st::settingsButton,
			{ &st::menuIconFave }
		)->setClickedCallback([=] {
			if (const auto strong = weakController.get()) {
				ShowLocalBookmarksBox(strong);
			}
		});

		::Settings::AddButtonWithIcon(
			container,
			rpl::single(u"Math & Expression Evaluator..."_q),
			st::settingsButton,
			{ &st::menuIconEmojiObjects }
		)->setClickedCallback([=] {
			if (const auto strong = weakController.get()) {
				ShowMathEvaluatorBox(strong);
			}
		});

		::Settings::AddButtonWithIcon(
			container,
			rpl::single(u"Backup & Restore (.sparkbackup.json)..."_q),
			st::settingsButton,
			{ &st::menuIconExport }
		)->setClickedCallback([=] {
			if (const auto strong = weakController.get()) {
				ShowBackupRestoreBox(strong);
			}
		});

		::Settings::AddButtonWithIcon(
			container,
			rpl::single(u"Floating Always-on-Top Audio Mini-Player"_q),
			st::settingsButton,
			{ &st::menuIconSoundOn }
		)->setClickedCallback([] {
			ToggleAudioMiniPlayer();
		});

		::Ui::AddSkip(container);
		::Ui::AddDividerText(
			container,
			rpl::single(
				u"Manage private local bookmarks, evaluate expressions offline, "
				u"and export or restore Spark preferences and rules as a single "
				u".sparkbackup.json file."_q));
	}
	::Ui::AddSkip(container);
}

class SparkSection final : public ::Settings::Section<SparkSection> {
public:
	SparkSection(
		QWidget *parent,
		not_null<Window::SessionController*> controller);

	[[nodiscard]] rpl::producer<QString> title() override;

private:
	void setupContent();

};

SparkSection::SparkSection(
	QWidget *parent,
	not_null<Window::SessionController*> controller)
: Section(parent, controller) {
	setupContent();
}

rpl::producer<QString> SparkSection::title() {
	return rpl::single(u"Spark Settings"_q);
}

void SparkSection::setupContent() {
	const auto content = ::Ui::CreateChild<::Ui::VerticalLayout>(this);
	BuildSparkSettingsContent(
		content,
		controller(),
		static_cast<AccountId>(controller()->session().userId().bare));
	::Ui::ResizeFitChild(this, content);
}

[[nodiscard]] Window::SessionController *ResolveSessionController(
		QWidget *parent,
		AccountId accountId) {
	if (!Core::IsAppLaunched()) {
		return nullptr;
	}
	if (parent) {
		if (const auto window = Core::App().findWindow(parent)) {
			if (const auto sc = window->sessionController()) {
				if (!accountId
					|| static_cast<AccountId>(sc->session().userId().bare)
						== accountId) {
					return sc;
				}
			}
		}
	}
	if (accountId != 0) {
		for (const auto &[index, account] : Core::App().domain().accounts()) {
			if (const auto session = account->maybeSession()) {
				if (static_cast<AccountId>(session->userId().bare)
						== accountId) {
					if (const auto sep = Core::App().separateWindowFor(
							not_null(account.get()))) {
						if (const auto sc = sep->sessionController()) {
							return sc;
						}
					}
					if (const auto prim = Core::App().activePrimaryWindow()) {
						if (const auto sc = prim->sessionController()) {
							if (&sc->session() == session) {
								return sc;
							}
						}
					}
				}
			}
		}
	}
	if (const auto primary = Core::App().activePrimaryWindow()) {
		if (const auto sc = primary->sessionController()) {
			if (!accountId
				|| static_cast<AccountId>(sc->session().userId().bare)
					== accountId) {
				return sc;
			}
		}
	}
	return nullptr;
}

} // namespace

::Settings::Type SparkSettingsId() {
	return SparkSection::Id();
}

void ShowSparkSettingsPreLogin(QWidget *parent) {
	auto box = Box([=](not_null<::Ui::GenericBox*> box) {
		box->setTitle(rpl::single(u"Spark Settings"_q));
		box->setWidth(st::boxWideWidth);
		box->addButton(rpl::single(u"Close"_q), [=] { box->closeBox(); });
		BuildSparkSettingsContent(box->verticalLayout(), nullptr, 0);
	});
	if (parent && Core::IsAppLaunched()) {
		if (const auto window = Core::App().findWindow(parent)) {
			window->show(std::move(box), ::Ui::LayerOption::CloseOther);
			return;
		}
	}
	::Ui::show(std::move(box));
}

void AddSparkStarIcon(
		not_null<::Ui::SettingsButton*> button,
		bool isDrawerMenu) {
	const auto badge = ::Ui::CreateChild<::Ui::RpWidget>(button.get());
	badge->setAttribute(Qt::WA_TransparentForMouseEvents);

	const auto slotSize = st::menuIconSettings.size();
	const auto badgeSize = slotSize.isEmpty()
		? QSize(style::ConvertScale(24), style::ConvertScale(24))
		: slotSize;
	badge->resize(badgeSize);
	badge->show();

	badge->paintRequest(
	) | rpl::on_next([=] {
		auto p = Painter(badge);
		auto hq = PainterHighQualityEnabler(p);

		const auto w = float64(badge->width());
		const auto h = float64(badge->height());
		const auto side = std::min(w, h);

		const auto mainCenter = QPointF(w * 0.46, h * 0.54);
		const auto mainRadius = side * (isDrawerMenu ? 0.40 : 0.38);
		const auto mainStar = MakeFourPointStarPath(
			mainCenter,
			mainRadius,
			0.08);

		const auto accentCenter = QPointF(w * 0.78, h * 0.24);
		const auto accentRadius = side * 0.16;
		const auto accentStar = MakeFourPointStarPath(
			accentCenter,
			accentRadius,
			0.06);

		auto gradient = QLinearGradient(
			QPointF(w * 0.12, h * 0.12),
			QPointF(w * 0.88, h * 0.88));
		gradient.setColorAt(0.0, QColor(0x38, 0xBD, 0xF8));
		gradient.setColorAt(1.0, QColor(0x25, 0x63, 0xEB));

		p.setPen(Qt::NoPen);
		p.fillPath(mainStar, gradient);
		p.fillPath(accentStar, gradient);
	}, badge->lifetime());

	button->sizeValue(
	) | rpl::on_next([=](const QSize &s) {
		badge->moveToLeft(
			button->st().iconLeft
				+ (badgeSize.width() - badge->width()) / 2,
			(s.height() - badge->height()) / 2,
			s.width());
	}, badge->lifetime());
}

SparkSettingsBox::SparkSettingsBox(QWidget *, AccountId accountId)
: _accountId(accountId) {
}

SparkSettingsBox::~SparkSettingsBox() {
	SparkSettings::sync();
}

void SparkSettingsBox::prepare() {
	setTitle(rpl::single(u"Spark Settings"_q));
	setDimensions(st::boxWideWidth, st::boxMaxListHeight);
	addButton(rpl::single(u"Close"_q), [=] { closeBox(); });

	auto content = object_ptr<::Ui::VerticalLayout>(this);
	BuildSparkSettingsContent(
		content.data(),
		ResolveSessionController(this, _accountId),
		_accountId);
	setInnerWidget(std::move(content));
}

void SparkSettingsBox::Show(QWidget *parent, AccountId accountId) {
	if (const auto sc = ResolveSessionController(parent, accountId)) {
		sc->showSettings(SparkSettingsId());
		return;
	}
	if (!accountId) {
		ShowSparkSettingsPreLogin(parent);
		return;
	}
	ShowSparkLayerBox(nullptr, parent, Box<SparkSettingsBox>(accountId));
}

#else // SPARK_DESKTOP_BUILD

namespace {

QLabel *Label(QWidget *parent, const QString &text) {
	const auto label = new QLabel(text, parent);
	label->setTextFormat(Qt::PlainText);
	label->setWordWrap(true);
	return label;
}

QVBoxLayout *Page(QTabWidget *tabs, const QString &title) {
	const auto page = new QWidget(tabs);
	const auto layout = new QVBoxLayout(page);
	const auto scroll = new QScrollArea(tabs);
	scroll->setWidgetResizable(true);
	scroll->setFrameShape(QFrame::NoFrame);
	scroll->setWidget(page);
	tabs->addTab(scroll, title);
	return layout;
}

} // namespace

SparkSettingsBox::SparkSettingsBox(QWidget *parent, AccountId accountId)
: QDialog(parent)
, _accountId(accountId) {
	setAttribute(Qt::WA_DeleteOnClose);
	setProperty("sparkSensitiveOverlay", true);
	setObjectName(QStringLiteral("sparkSettings"));
	setWindowTitle(QStringLiteral("Spark Settings"));
	const auto layout = new QVBoxLayout(this);
	layout->addWidget(Label(
		this,
		QStringLiteral("Spark • local controls\nThese preferences apply to this installation. Existing per-chat ghost overrides take precedence.")));
	const auto tabs = new QTabWidget(this);
	layout->addWidget(tabs);

	const auto privacy = Page(tabs, QStringLiteral("Privacy"));
	const auto ghost = [this, privacy](
			GhostSubMode mode,
			const QString &name,
			const QString &label,
			const QString &description) {
		addToggle(
			privacy,
			name,
			label,
			[mode] { return SparkSettings::ghostEnabled(mode); },
			[this, mode](bool enabled) {
				auto mask = SparkSettings::ghostSubModes();
				ghostSet(mask, mode, enabled);
				SparkSettings::setGhostSubModes(mask);
				if (enabled
					&& mode == GhostSubMode::OnlineStatus
					&& hasHost(_accountId)) {
					host(_accountId).sendAccountUpdateStatus(true);
				}
			},
			description);
	};
	ghost(
		GhostSubMode::OnlineStatus,
		QStringLiteral("sparkGhostOffline"),
		QStringLiteral("Always appear offline"),
		QStringLiteral("Suppress online reports. Sending or other devices can still affect server-visible activity."));
	ghost(
		GhostSubMode::ReadReceipts,
		QStringLiteral("sparkGhostReads"),
		QStringLiteral("Do not send read receipts"),
		QStringLiteral("Keep local read watermarks; do not send automatic read-history requests. Explicit manual reads are intentional."));
	ghost(
		GhostSubMode::Stories,
		QStringLiteral("sparkGhostStories"),
		QStringLiteral("Do not report story views"),
		QStringLiteral("Suppress both story read notifications and view increments."));
	ghost(
		GhostSubMode::TypingActions,
		QStringLiteral("sparkGhostTyping"),
		QStringLiteral("Hide typing / recording / upload activity"),
		QStringLiteral("Gate outbound activity reports, not local recording or transfer progress."));
	addToggle(
		privacy,
		QStringLiteral("sparkReadOnSend"),
		QStringLiteral("Send real reads when replying"),
		[] { return SparkSettings::sendReadOnOutgoing(); },
		[](bool value) { SparkSettings::setSendReadOnOutgoing(value); },
		QStringLiteral("Opt-in exception to ghost reads. Leave off if you want chats to remain unread on the server."));
	const auto panic = new QPushButton(
		QStringLiteral("Enable streamer cover • Ctrl+Shift+H to exit"),
		this);
	panic->setObjectName(QStringLiteral("sparkEnableStreamer"));
	panic->setEnabled(_accountId != 0 && hasHost(_accountId));
	privacy->addWidget(panic);
	connect(panic, &QPushButton::clicked, this, [accountId = _accountId] {
		SparkSettings::setStreamerMode(true);
		AntiDeleteController::instance().purgeAll();
		if (hasHost(accountId)) {
			host(accountId).clearDeletedBadges();
		}
		privacyModeChanged(true);
	});
	privacy->addWidget(Label(
		this,
		QStringLiteral("Streamer mode covers registered app windows and closes local AI/settings overlays. It is visual protection, not a guarantee against other devices or external capture tools.")));
	privacy->addStretch();

	const auto ai = Page(tabs, QStringLiteral("Local AI"));
	addToggle(
		ai,
		QStringLiteral("sparkSemanticSearch"),
		QStringLiteral("Semantic search"),
		[] { return SparkSettings::semanticSearchEnabled(); },
		[](bool value) { SparkSettings::setSemanticSearchEnabled(value); });
	addToggle(
		ai,
		QStringLiteral("sparkWhisper"),
		QStringLiteral("Local voice transcription"),
		[] { return SparkSettings::voiceTranscriptionEnabled(); },
		[](bool value) { SparkSettings::setVoiceTranscriptionEnabled(value); });
	ai->addWidget(Label(
		this,
		QStringLiteral("Qwen: Ctrl+Shift+T translates a draft to English; Ctrl+Shift+R rewrites it. Whisper: use the menu on a downloaded voice message. Search and unread digest: Ctrl+K. Model work runs locally, off the UI thread.")));
	const auto addModel = [this, ai](
			const QString &label,
			std::function<QString()> read,
			std::function<void(QString)> write,
			const QString &filter) {
		const auto button = new QPushButton(label, this);
		const auto status = Label(
			this,
			QFileInfo(read()).isFile()
				? QStringLiteral("Model file available")
				: QStringLiteral("Model file missing"));
		ai->addWidget(button);
		ai->addWidget(status);
		connect(button, &QPushButton::clicked, this, [this, read, write, filter, status] {
			const auto path = QFileDialog::getOpenFileName(
				this,
				QStringLiteral("Choose local model"),
				read(),
				filter);
			if (path.isEmpty()) {
				return;
			}
			write(path);
			status->setText(QStringLiteral("Selected: %1").arg(
				QFileInfo(path).fileName()));
		});
	};
	addModel(
		QStringLiteral("Choose Qwen GGUF"),
		[] { return SparkSettings::llmModelPath(); },
		[](QString value) { SparkSettings::setLlmModelPath(value); },
		QStringLiteral("GGUF models (*.gguf)"));
	addModel(
		QStringLiteral("Choose Whisper model"),
		[] { return SparkSettings::whisperModelPath(); },
		[](QString value) { SparkSettings::setWhisperModelPath(value); },
		QStringLiteral("Whisper models (*.bin)"));
	addModel(
		QStringLiteral("Choose E5 ONNX model"),
		[] { return SparkSettings::embeddingModelPath(); },
		[](QString value) { SparkSettings::setEmbeddingModelPath(value); },
		QStringLiteral("ONNX models (*.onnx)"));
	ai->addWidget(Label(
		this,
		QStringLiteral("The embedding model requires its matching tokenizer.json beside it. File availability does not prove model compatibility.")));
	const auto threads = new QSpinBox(this);
	threads->setObjectName(QStringLiteral("sparkLlmThreads"));
	threads->setRange(1, 64);
	threads->setValue(SparkSettings::llmThreads());
	threads->setPrefix(QStringLiteral("Inference threads: "));
	ai->addWidget(threads);
	connect(threads, &QSpinBox::valueChanged, this, [](int value) {
		SparkSettings::setLlmThreads(value);
	});
	ai->addStretch();

	const auto history = Page(tabs, QStringLiteral("History"));
	addToggle(
		history,
		QStringLiteral("sparkSaveOwnDeletes"),
		QStringLiteral("Keep messages I delete locally"),
		[] { return SparkSettings::saveSelfDeleted(); },
		[](bool value) { SparkSettings::setSaveSelfDeleted(value); });
	addToggle(
		history,
		QStringLiteral("sparkSaveTtl"),
		QStringLiteral("Retain expired messages that were already cached"),
		[] { return SparkSettings::saveTtlExpiredMessages(); },
		[](bool value) { SparkSettings::setSaveTtlExpiredMessages(value); },
		QStringLiteral("Local retention only. It cannot recover media or messages this installation never received."));
	history->addWidget(Label(
		this,
		QStringLiteral("Anti-recall and edit history capture received content before deletion/editing. Use View Edit & Delete History in a message menu. The archive uses SQLCipher and a protected random local key; account data is not exported here.")));
	const auto opacity = new QSpinBox(this);
	opacity->setRange(10, 100);
	opacity->setValue(qRound(SparkSettings::deletedBubbleOpacity() * 100));
	opacity->setPrefix(QStringLiteral("Deleted bubble opacity: "));
	opacity->setSuffix(QStringLiteral("%"));
	history->addWidget(opacity);
	connect(opacity, &QSpinBox::valueChanged, this, [](int value) {
		SparkSettings::setDeletedBubbleOpacity(value / 100.);
	});
	history->addStretch();

	const auto plugins = Page(tabs, QStringLiteral("Plugins"));
	plugins->addWidget(Label(
		this,
		QStringLiteral("Desktop Python compatibility layer: native message/app events, menus and descriptor settings. Plugins currently run with process permissions, NOT a security sandbox. Android JVM/Xposed hooks and server entitlements are not provided.")));
	const auto manager = new QPushButton(
		QStringLiteral("Open trusted plugin manager"),
		this);
	manager->setObjectName(QStringLiteral("sparkPluginManager"));
	plugins->addWidget(manager);
	connect(manager, &QPushButton::clicked, this, [this] {
		ShowPluginManager(this, _accountId);
	});
	plugins->addStretch();

	const auto buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
	layout->addWidget(buttons);
	connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::close);
	SparkSettings::changes() | rpl::on_next([this](const QString &) {
		refresh();
	}, _changes);
}

SparkSettingsBox::~SparkSettingsBox() {
	_changes.destroy();
	SparkSettings::sync();
}

void SparkSettingsBox::Show(QWidget *parent, AccountId accountId) {
	if (!parent || SparkSettings::streamerMode()) {
		return;
	}
	for (const auto widget : QApplication::topLevelWidgets()) {
		if (widget && widget->objectName() == QStringLiteral("sparkSettings")) {
			widget->show();
			widget->raise();
			widget->activateWindow();
			return;
		}
	}
	if (!accountId) {
		accountId = host().activeAccountId();
	}
	const auto box = new SparkSettingsBox(parent, accountId);
	box->show();
	box->raise();
	box->activateWindow();
}

void SparkSettingsBox::addToggle(
		QVBoxLayout *layout,
		const QString &name,
		const QString &label,
		std::function<bool()> read,
		std::function<void(bool)> write,
		const QString &description) {
	const auto field = new QCheckBox(label, this);
	field->setObjectName(name);
	field->setChecked(read());
	layout->addWidget(field);
	if (!description.isEmpty()) {
		layout->addWidget(Label(this, description));
	}
	_toggles.emplace_back(field, std::move(read));
	connect(field, &QCheckBox::toggled, this, [write = std::move(write)](bool value) {
		write(value);
	});
}

void SparkSettingsBox::refresh() {
	for (const auto &[field, read] : _toggles) {
		const auto blocked = QSignalBlocker(field);
		field->setChecked(read());
	}
}

#endif // SPARK_DESKTOP_BUILD

} // namespace Spark::Ui
