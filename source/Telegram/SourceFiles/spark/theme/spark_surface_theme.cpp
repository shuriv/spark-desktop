// Spark Desktop - Semantic 12-role palette, 5-layer glass opacity,
// switchable composer style, WCAG contrast guard, and .sparktheme.json v3.
#include "spark/theme/spark_surface_theme.h"

#include "spark/spark_i18n.h"
#include "spark/spark_settings.h"
#include "spark/theme/spark_wallpaper_engine.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QSettings>
#include <QtCore/QThread>
#include <QtGui/QPainter>
#include <QtWidgets/QWidget>

#include <rpl/event_stream.h>
#include <rpl/rpl.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <mutex>

#if defined(SPARK_DESKTOP_BUILD)
#include "core/application.h"
#include "core/core_settings.h"
#include "mainwindow.h"
#include "storage/localstorage.h"
#include "styles/style_layers.h"
#include "styles/style_widgets.h"
#include "ui/layers/box_content.h"
#include "ui/layers/layer_widget.h"
#include "ui/style/style_core.h"
#include "ui/style/style_core_icon.h"
#include "ui/style/style_core_palette.h"
#include "window/themes/window_theme.h"
#include "window/themes/window_themes_embedded.h"
#include "window/window_controller.h"

#include <crl/crl_on_main.h>
#endif // SPARK_DESKTOP_BUILD

namespace Spark {
namespace {

constexpr auto kSettingsGroup = "SparkDesktop";
constexpr auto kKeyCustomColorsEnabled = "Theme.CustomColorsEnabled";
constexpr auto kKeyColorPrefix = "Theme.Color.";
constexpr auto kKeySurfaceGlassOpacity = "Theme.SurfaceGlassOpacity";
constexpr auto kKeyFolderRailGlassOpacity = "Theme.FolderRailGlassOpacity";
constexpr auto kKeySidebarGlassOpacity = "Theme.SidebarGlassOpacity";
constexpr auto kKeyHeaderGlassOpacity = "Theme.HeaderGlassOpacity";
constexpr auto kKeyChatGlassOpacity = "Theme.ChatGlassOpacity";
constexpr auto kKeyComposerGlassOpacity = "Theme.ComposerGlassOpacity";
constexpr auto kKeyComposerStyle = "Theme.ComposerStyle";

constexpr int kDefaultSurfaceGlassOpacity = 78;
constexpr int kDefaultFolderRailGlassOpacity = 86;
constexpr int kDefaultSidebarGlassOpacity = 82;
constexpr int kDefaultHeaderGlassOpacity = 86;
constexpr int kDefaultChatGlassOpacity = 42;
constexpr int kDefaultComposerGlassOpacity = 84;

[[nodiscard]] const char *RoleKeySuffix(UiElementColorRole role) {
	switch (role) {
	case UiElementColorRole::SidebarBg: return "SidebarBg";
	case UiElementColorRole::SidebarActiveBg: return "SidebarActiveBg";
	case UiElementColorRole::HeaderBg: return "HeaderBg";
	case UiElementColorRole::ComposerBg: return "ComposerBg";
	case UiElementColorRole::IncomingBubbleBg: return "IncomingBubbleBg";
	case UiElementColorRole::OutgoingBubbleBg: return "OutgoingBubbleBg";
	case UiElementColorRole::AccentColor: return "AccentColor";
	case UiElementColorRole::PrimaryTextFg: return "PrimaryTextFg";
	case UiElementColorRole::FolderRailBg: return "FolderRailBg";
	case UiElementColorRole::ElevatedSurfaceBg: return "ElevatedSurfaceBg";
	case UiElementColorRole::MutedSurfaceBg: return "MutedSurfaceBg";
	case UiElementColorRole::SecondaryTextFg: return "SecondaryTextFg";
	}
	return "SidebarBg";
}

[[nodiscard]] int RoleIndex(UiElementColorRole role) {
	const int idx = static_cast<int>(role);
	return (idx >= 0 && idx < SurfaceTheme::kRoleCount) ? idx : 0;
}

[[nodiscard]] UiElementColorRole RoleFromIndex(int index) {
	return static_cast<UiElementColorRole>(
		std::clamp(index, 0, SurfaceTheme::kRoleCount - 1));
}

[[nodiscard]] QString SettingsFilePath() {
	if (!qEnvironmentVariable("SPARK_PROFILE_DIR").isEmpty()) {
		return SparkSettings::appDataDir() + QStringLiteral("/settings.ini");
	}
	return QSettings(
		QSettings::IniFormat,
		QSettings::UserScope,
		QStringLiteral("SparkDesktop"),
		QStringLiteral("Spark")).fileName();
}

[[nodiscard]] QString EncodeColor(const QColor &color) {
	return color.name(QColor::HexArgb);
}

[[nodiscard]] std::optional<QColor> DecodeColor(const QString &value) {
	const auto trimmed = value.trimmed();
	if (trimmed.isEmpty()) {
		return std::nullopt;
	}
	const auto parsed = QColor::fromString(trimmed);
	return parsed.isValid() ? std::optional<QColor>(parsed) : std::nullopt;
}

[[nodiscard]] bool IsMainGuiThread() {
	const auto *app = QCoreApplication::instance();
	return app && (QThread::currentThread() == app->thread());
}

[[nodiscard]] double SrgbChannelLinear(int c) {
	const double s = std::clamp(c / 255.0, 0.0, 1.0);
	return (s <= 0.03928) ? (s / 12.92) : std::pow((s + 0.055) / 1.055, 2.4);
}

[[nodiscard]] double RelativeLuminance(const QColor &c) {
	return 0.2126 * SrgbChannelLinear(c.red())
		+ 0.7152 * SrgbChannelLinear(c.green())
		+ 0.0722 * SrgbChannelLinear(c.blue());
}

#if defined(SPARK_DESKTOP_BUILD)

[[nodiscard]] QColor BlendColors(const QColor &a, const QColor &b, double t) {
	const double clamped = std::clamp(t, 0.0, 1.0);
	const double inv = 1.0 - clamped;
	return QColor(
		std::clamp(int(std::lround(a.red() * inv + b.red() * clamped)), 0, 255),
		std::clamp(int(std::lround(a.green() * inv + b.green() * clamped)), 0, 255),
		std::clamp(int(std::lround(a.blue() * inv + b.blue() * clamped)), 0, 255),
		a.alpha());
}

[[nodiscard]] QColor ForceOpaque(const QColor &c) {
	return QColor(c.red(), c.green(), c.blue(), 255);
}

[[nodiscard]] QColor DeriveHoverColor(const QColor &base) {
	const bool dark = (base.lightnessF() < 0.5);
	return BlendColors(base, dark ? QColor(255, 255, 255) : QColor(0, 0, 0), dark ? 0.09 : 0.06);
}

[[nodiscard]] QColor DeriveOpaqueHoverColor(const QColor &base) {
	return DeriveHoverColor(ForceOpaque(base));
}

[[nodiscard]] QColor DeriveRippleColor(const QColor &base) {
	const bool dark = (base.lightnessF() < 0.5);
	return BlendColors(base, dark ? QColor(255, 255, 255) : QColor(0, 0, 0), dark ? 0.15 : 0.11);
}

[[nodiscard]] QColor DeriveHairlineBorder(const QColor &base) {
	const bool dark = (base.lightnessF() < 0.5);
	QColor out = BlendColors(base, dark ? QColor(255, 255, 255) : QColor(0, 0, 0), dark ? 0.16 : 0.14);
	out.setAlpha(dark ? 95 : 80);
	return out;
}

[[nodiscard]] QColor DeriveSelectedBubbleColor(const QColor &base) {
	return BlendColors(base, st::windowBgActive->c, 0.18);
}

[[nodiscard]] QColor DeriveServicePillColor(const QColor &base) {
	QColor out = base;
	out.setAlpha(std::clamp(base.alpha(), 170, 235));
	return out;
}

[[nodiscard]] QColor ClampElevatedFloor(const QColor &base) {
	// Keep context menus and modals readable (opacity floor >= 85% / alpha >= 217).
	QColor out = base;
	if (out.alpha() < 217) {
		out.setAlpha(217);
	}
	return out;
}

[[nodiscard]] QColor DeriveHeaderTone(const QColor &base) {
	const auto floored = ClampElevatedFloor(base);
	const bool dark = (floored.lightnessF() < 0.5);
	return BlendColors(floored, dark ? QColor(255, 255, 255) : QColor(0, 0, 0), dark ? 0.04 : 0.03);
}

[[nodiscard]] QColor DeriveDividerFill(const QColor &base) {
	const bool dark = (base.lightnessF() < 0.5);
	return BlendColors(base, dark ? QColor(0, 0, 0) : QColor(255, 255, 255), dark ? 0.22 : 0.14);
}

[[nodiscard]] QColor DeriveSubtleTrack(const QColor &base) {
	QColor out = base;
	out.setAlpha(45);
	return out;
}

QColor IdentityTransform(const QColor &c) {
	return c;
}

struct PaletteTarget final {
	UiElementColorRole role;
	const char *key;
	QColor (*readDefault)();
	QColor (*derive)(const QColor &);
};

constexpr std::size_t kPaletteTargetCount = 128;

const std::array<PaletteTarget, kPaletteTargetCount> &PaletteTargets() {
	static const std::array<PaletteTarget, kPaletteTargetCount> kTargets = { {
		// FolderRailBg
		{ UiElementColorRole::FolderRailBg, "sideBarBg", []() -> QColor { return st::sideBarBg->c; }, &IdentityTransform },
		{ UiElementColorRole::FolderRailBg, "sideBarBgActive", []() -> QColor { return st::sideBarBgActive->c; }, &DeriveHoverColor },
		{ UiElementColorRole::FolderRailBg, "sideBarBgRipple", []() -> QColor { return st::sideBarBgRipple->c; }, &DeriveRippleColor },
		// SidebarBg
		{ UiElementColorRole::SidebarBg, "dialogsBg", []() -> QColor { return st::dialogsBg->c; }, &IdentityTransform },
		{ UiElementColorRole::SidebarBg, "dialogsBgOver", []() -> QColor { return st::dialogsBgOver->c; }, &DeriveHoverColor },
		{ UiElementColorRole::SidebarBg, "dialogsRippleBg", []() -> QColor { return st::dialogsRippleBg->c; }, &DeriveRippleColor },
		// SidebarActiveBg
		{ UiElementColorRole::SidebarActiveBg, "dialogsBgActive", []() -> QColor { return st::dialogsBgActive->c; }, &IdentityTransform },
		{ UiElementColorRole::SidebarActiveBg, "dialogsRippleBgActive", []() -> QColor { return st::dialogsRippleBgActive->c; }, &DeriveRippleColor },
		// HeaderBg & Window Title Bar (including right-side minimize/maximize/close controls & music bar)
		{ UiElementColorRole::HeaderBg, "topBarBg", []() -> QColor { return st::topBarBg->c; }, &IdentityTransform },
		{ UiElementColorRole::HeaderBg, "mediaPlayerBg", []() -> QColor { return st::mediaPlayerBg->c; }, &IdentityTransform },
		{ UiElementColorRole::HeaderBg, "titleBg", []() -> QColor { return st::titleBg->c; }, &ForceOpaque },
		{ UiElementColorRole::HeaderBg, "titleBgActive", []() -> QColor { return st::titleBgActive->c; }, &ForceOpaque },
		{ UiElementColorRole::HeaderBg, "titleButtonBg", []() -> QColor { return st::titleButtonBg->c; }, &ForceOpaque },
		{ UiElementColorRole::HeaderBg, "titleButtonBgActive", []() -> QColor { return st::titleButtonBgActive->c; }, &ForceOpaque },
		{ UiElementColorRole::HeaderBg, "titleButtonBgOver", []() -> QColor { return st::titleButtonBgOver->c; }, &DeriveOpaqueHoverColor },
		{ UiElementColorRole::HeaderBg, "titleButtonBgActiveOver", []() -> QColor { return st::titleButtonBgActiveOver->c; }, &DeriveOpaqueHoverColor },
		{ UiElementColorRole::HeaderBg, "titleButtonCloseBg", []() -> QColor { return st::titleButtonCloseBg->c; }, &ForceOpaque },
		{ UiElementColorRole::HeaderBg, "titleButtonCloseBgActive", []() -> QColor { return st::titleButtonCloseBgActive->c; }, &ForceOpaque },
		{ UiElementColorRole::HeaderBg, "historyPinnedBg", []() -> QColor { return st::historyPinnedBg->c; }, &IdentityTransform },
		// 4: ComposerBg (5)
		{ UiElementColorRole::ComposerBg, "historyComposeAreaBg", []() -> QColor { return st::historyComposeAreaBg->c; }, &IdentityTransform },
		{ UiElementColorRole::ComposerBg, "historyReplyBg", []() -> QColor { return st::historyReplyBg->c; }, &IdentityTransform },
		{ UiElementColorRole::ComposerBg, "historyComposeButtonBg", []() -> QColor { return st::historyComposeButtonBg->c; }, &IdentityTransform },
		{ UiElementColorRole::ComposerBg, "historyComposeButtonBgOver", []() -> QColor { return st::historyComposeButtonBgOver->c; }, &DeriveHoverColor },
		{ UiElementColorRole::ComposerBg, "historyComposeButtonBgRipple", []() -> QColor { return st::historyComposeButtonBgRipple->c; }, &DeriveRippleColor },
		// 5: IncomingBubbleBg (2)
		{ UiElementColorRole::IncomingBubbleBg, "msgInBg", []() -> QColor { return st::msgInBg->c; }, &IdentityTransform },
		{ UiElementColorRole::IncomingBubbleBg, "msgInBgSelected", []() -> QColor { return st::msgInBgSelected->c; }, &DeriveSelectedBubbleColor },
		// 6: OutgoingBubbleBg (2)
		{ UiElementColorRole::OutgoingBubbleBg, "msgOutBg", []() -> QColor { return st::msgOutBg->c; }, &IdentityTransform },
		{ UiElementColorRole::OutgoingBubbleBg, "msgOutBgSelected", []() -> QColor { return st::msgOutBgSelected->c; }, &DeriveSelectedBubbleColor },
		// 7: ElevatedSurfaceBg (16: unified Settings, MainMenu, boxes, context menus & emoji/sticker panel)
		{ UiElementColorRole::ElevatedSurfaceBg, "windowBg", []() -> QColor { return st::windowBg->c; }, &ClampElevatedFloor },
		{ UiElementColorRole::ElevatedSurfaceBg, "windowBgOver", []() -> QColor { return st::windowBgOver->c; }, &DeriveHoverColor },
		{ UiElementColorRole::ElevatedSurfaceBg, "windowBgRipple", []() -> QColor { return st::windowBgRipple->c; }, &DeriveRippleColor },
		{ UiElementColorRole::ElevatedSurfaceBg, "boxBg", []() -> QColor { return st::boxBg->c; }, &ClampElevatedFloor },
		{ UiElementColorRole::ElevatedSurfaceBg, "boxSearchBg", []() -> QColor { return st::boxSearchBg->c; }, &ClampElevatedFloor },
		{ UiElementColorRole::ElevatedSurfaceBg, "mainMenuBg", []() -> QColor { return st::mainMenuBg->c; }, &ClampElevatedFloor },
		{ UiElementColorRole::ElevatedSurfaceBg, "mainMenuCoverBg", []() -> QColor { return st::mainMenuCoverBg->c; }, &DeriveHeaderTone },
		{ UiElementColorRole::ElevatedSurfaceBg, "mainMenuCloudBg", []() -> QColor { return st::mainMenuCloudBg->c; }, &DeriveHoverColor },
		{ UiElementColorRole::ElevatedSurfaceBg, "menuBg", []() -> QColor { return st::menuBg->c; }, &ClampElevatedFloor },
		{ UiElementColorRole::ElevatedSurfaceBg, "menuBgOver", []() -> QColor { return st::menuBgOver->c; }, &DeriveHoverColor },
		{ UiElementColorRole::ElevatedSurfaceBg, "menuBgRipple", []() -> QColor { return st::menuBgRipple->c; }, &DeriveRippleColor },
		{ UiElementColorRole::ElevatedSurfaceBg, "mediaviewMenuBg", []() -> QColor { return st::mediaviewMenuBg->c; }, &ClampElevatedFloor },
		{ UiElementColorRole::ElevatedSurfaceBg, "groupCallMenuBg", []() -> QColor { return st::groupCallMenuBg->c; }, &ClampElevatedFloor },
		{ UiElementColorRole::ElevatedSurfaceBg, "emojiPanBg", []() -> QColor { return st::emojiPanBg->c; }, &ClampElevatedFloor },
		{ UiElementColorRole::ElevatedSurfaceBg, "emojiPanHeaderBg", []() -> QColor { return st::emojiPanHeaderBg->c; }, &DeriveHeaderTone },
		{ UiElementColorRole::ElevatedSurfaceBg, "emojiPanCategories", []() -> QColor { return st::emojiPanCategories->c; }, &DeriveDividerFill },
		// 8: MutedSurfaceBg (20: inputs, dividers, sliders, scrollbars, search bar, light buttons, unread bar)
		{ UiElementColorRole::MutedSurfaceBg, "boxDividerBg", []() -> QColor { return st::boxDividerBg->c; }, &DeriveDividerFill },
		{ UiElementColorRole::MutedSurfaceBg, "boxDividerFg", []() -> QColor { return st::boxDividerFg->c; }, &DeriveHairlineBorder },
		{ UiElementColorRole::MutedSurfaceBg, "filterInputInactiveBg", []() -> QColor { return st::filterInputInactiveBg->c; }, &IdentityTransform },
		{ UiElementColorRole::MutedSurfaceBg, "filterInputActiveBg", []() -> QColor { return st::filterInputActiveBg->c; }, &DeriveHoverColor },
		{ UiElementColorRole::MutedSurfaceBg, "inputBorderFg", []() -> QColor { return st::inputBorderFg->c; }, &DeriveHairlineBorder },
		{ UiElementColorRole::MutedSurfaceBg, "searchedBarBg", []() -> QColor { return st::searchedBarBg->c; }, &IdentityTransform },
		{ UiElementColorRole::MutedSurfaceBg, "mediaPlayerInactiveFg", []() -> QColor { return st::mediaPlayerInactiveFg->c; }, &DeriveHoverColor },
		{ UiElementColorRole::MutedSurfaceBg, "stickerPanDeleteBg", []() -> QColor { return st::stickerPanDeleteBg->c; }, &IdentityTransform },
		{ UiElementColorRole::MutedSurfaceBg, "lightButtonBg", []() -> QColor { return st::lightButtonBg->c; }, &IdentityTransform },
		{ UiElementColorRole::MutedSurfaceBg, "lightButtonBgOver", []() -> QColor { return st::lightButtonBgOver->c; }, &DeriveHoverColor },
		{ UiElementColorRole::MutedSurfaceBg, "lightButtonBgRipple", []() -> QColor { return st::lightButtonBgRipple->c; }, &DeriveRippleColor },
		{ UiElementColorRole::MutedSurfaceBg, "historyUnreadBarBg", []() -> QColor { return st::historyUnreadBarBg->c; }, &IdentityTransform },
		{ UiElementColorRole::MutedSurfaceBg, "historyUnreadBarBorder", []() -> QColor { return st::historyUnreadBarBorder->c; }, &DeriveHairlineBorder },
		{ UiElementColorRole::MutedSurfaceBg, "dialogsUnreadBgMuted", []() -> QColor { return st::dialogsUnreadBgMuted->c; }, &IdentityTransform },
		{ UiElementColorRole::MutedSurfaceBg, "msgServiceBg", []() -> QColor { return st::msgServiceBg->c; }, &DeriveServicePillColor },
		{ UiElementColorRole::MutedSurfaceBg, "sliderBgInactive", []() -> QColor { return st::sliderBgInactive->c; }, &DeriveHoverColor },
		{ UiElementColorRole::MutedSurfaceBg, "scrollBarBg", []() -> QColor { return st::scrollBarBg->c; }, &DeriveHairlineBorder },
		{ UiElementColorRole::MutedSurfaceBg, "scrollBarBgOver", []() -> QColor { return st::scrollBarBgOver->c; }, &DeriveRippleColor },
		{ UiElementColorRole::MutedSurfaceBg, "scrollBg", []() -> QColor { return st::scrollBg->c; }, &DeriveSubtleTrack },
		{ UiElementColorRole::MutedSurfaceBg, "shadowFg", []() -> QColor { return st::shadowFg->c; }, &DeriveHairlineBorder },
		// 9: AccentColor (25)
		{ UiElementColorRole::AccentColor, "windowBgActive", []() -> QColor { return st::windowBgActive->c; }, &ForceOpaque },
		{ UiElementColorRole::AccentColor, "windowActiveTextFg", []() -> QColor { return st::windowActiveTextFg->c; }, &ForceOpaque },
		{ UiElementColorRole::AccentColor, "activeButtonBg", []() -> QColor { return st::activeButtonBg->c; }, &ForceOpaque },
		{ UiElementColorRole::AccentColor, "activeButtonBgOver", []() -> QColor { return st::activeButtonBgOver->c; }, &DeriveHoverColor },
		{ UiElementColorRole::AccentColor, "activeButtonBgRipple", []() -> QColor { return st::activeButtonBgRipple->c; }, &DeriveRippleColor },
		{ UiElementColorRole::AccentColor, "lightButtonFg", []() -> QColor { return st::lightButtonFg->c; }, &ForceOpaque },
		{ UiElementColorRole::AccentColor, "lightButtonFgOver", []() -> QColor { return st::lightButtonFgOver->c; }, &ForceOpaque },
		{ UiElementColorRole::AccentColor, "mediaPlayerActiveFg", []() -> QColor { return st::mediaPlayerActiveFg->c; }, &ForceOpaque },
		{ UiElementColorRole::AccentColor, "mediaPlayerDisabledFg", []() -> QColor { return st::mediaPlayerDisabledFg->c; }, &DeriveHoverColor },
		{ UiElementColorRole::AccentColor, "mediaviewPlaybackActive", []() -> QColor { return st::mediaviewPlaybackActive->c; }, &ForceOpaque },
		{ UiElementColorRole::AccentColor, "sliderBgActive", []() -> QColor { return st::sliderBgActive->c; }, &ForceOpaque },
		{ UiElementColorRole::AccentColor, "dialogsUnreadBg", []() -> QColor { return st::dialogsUnreadBg->c; }, &ForceOpaque },
		{ UiElementColorRole::AccentColor, "dialogsVerifiedIconBg", []() -> QColor { return st::dialogsVerifiedIconBg->c; }, &ForceOpaque },
		{ UiElementColorRole::AccentColor, "dialogsVerifiedIconBgOver", []() -> QColor { return st::dialogsVerifiedIconBgOver->c; }, &ForceOpaque },
		{ UiElementColorRole::AccentColor, "stickerPanPremium1", []() -> QColor { return st::stickerPanPremium1->c; }, &ForceOpaque },
		{ UiElementColorRole::AccentColor, "stickerPanPremium2", []() -> QColor { return st::stickerPanPremium2->c; }, &ForceOpaque },
		{ UiElementColorRole::AccentColor, "callBarBg", []() -> QColor { return st::callBarBg->c; }, &ForceOpaque },
		{ UiElementColorRole::AccentColor, "msgInReplyBarColor", []() -> QColor { return st::msgInReplyBarColor->c; }, &ForceOpaque },
		{ UiElementColorRole::AccentColor, "msgOutReplyBarColor", []() -> QColor { return st::msgOutReplyBarColor->c; }, &ForceOpaque },
		{ UiElementColorRole::AccentColor, "historyReplyIconFg", []() -> QColor { return st::historyReplyIconFg->c; }, &ForceOpaque },
		{ UiElementColorRole::AccentColor, "activeLineFg", []() -> QColor { return st::activeLineFg->c; }, &ForceOpaque },
		{ UiElementColorRole::AccentColor, "sideBarTextFgActive", []() -> QColor { return st::sideBarTextFgActive->c; }, &ForceOpaque },
		{ UiElementColorRole::AccentColor, "sideBarIconFgActive", []() -> QColor { return st::sideBarIconFgActive->c; }, &ForceOpaque },
		{ UiElementColorRole::AccentColor, "sideBarBadgeBg", []() -> QColor { return st::sideBarBadgeBg->c; }, &ForceOpaque },
		{ UiElementColorRole::AccentColor, "sideBarBadgeBgActive", []() -> QColor { return st::sideBarBadgeBgActive->c; }, &ForceOpaque },
		// 10: PrimaryTextFg (17, always kept opaque for readability)
		{ UiElementColorRole::PrimaryTextFg, "windowFg", []() -> QColor { return st::windowFg->c; }, &ForceOpaque },
		{ UiElementColorRole::PrimaryTextFg, "windowFgOver", []() -> QColor { return st::windowFgOver->c; }, &ForceOpaque },
		{ UiElementColorRole::PrimaryTextFg, "windowBoldFg", []() -> QColor { return st::windowBoldFg->c; }, &ForceOpaque },
		{ UiElementColorRole::PrimaryTextFg, "windowBoldFgOver", []() -> QColor { return st::windowBoldFgOver->c; }, &ForceOpaque },
		{ UiElementColorRole::PrimaryTextFg, "boxTitleFg", []() -> QColor { return st::boxTitleFg->c; }, &ForceOpaque },
		{ UiElementColorRole::PrimaryTextFg, "boxTextFg", []() -> QColor { return st::boxTextFg->c; }, &ForceOpaque },
		{ UiElementColorRole::PrimaryTextFg, "dialogsNameFg", []() -> QColor { return st::dialogsNameFg->c; }, &ForceOpaque },
		{ UiElementColorRole::PrimaryTextFg, "dialogsNameFgOver", []() -> QColor { return st::dialogsNameFgOver->c; }, &ForceOpaque },
		{ UiElementColorRole::PrimaryTextFg, "historyTextInFg", []() -> QColor { return st::historyTextInFg->c; }, &ForceOpaque },
		{ UiElementColorRole::PrimaryTextFg, "historyTextOutFg", []() -> QColor { return st::historyTextOutFg->c; }, &ForceOpaque },
		{ UiElementColorRole::PrimaryTextFg, "historyComposeAreaFg", []() -> QColor { return st::historyComposeAreaFg->c; }, &ForceOpaque },
		{ UiElementColorRole::PrimaryTextFg, "titleButtonFgOver", []() -> QColor { return st::titleButtonFgOver->c; }, &ForceOpaque },
		{ UiElementColorRole::PrimaryTextFg, "titleButtonFgActiveOver", []() -> QColor { return st::titleButtonFgActiveOver->c; }, &ForceOpaque },
		{ UiElementColorRole::PrimaryTextFg, "titleFgActive", []() -> QColor { return st::titleFgActive->c; }, &ForceOpaque },
		{ UiElementColorRole::PrimaryTextFg, "emojiSubIconFgActive", []() -> QColor { return st::emojiSubIconFgActive->c; }, &ForceOpaque },
		{ UiElementColorRole::PrimaryTextFg, "callBarFg", []() -> QColor { return st::callBarFg->c; }, &ForceOpaque },
		{ UiElementColorRole::PrimaryTextFg, "stickerPanDeleteFg", []() -> QColor { return st::stickerPanDeleteFg->c; }, &ForceOpaque },
		// SecondaryTextFg (22)
		{ UiElementColorRole::SecondaryTextFg, "windowSubTextFg", []() -> QColor { return st::windowSubTextFg->c; }, &ForceOpaque },
		{ UiElementColorRole::SecondaryTextFg, "windowSubTextFgOver", []() -> QColor { return st::windowSubTextFgOver->c; }, &ForceOpaque },
		{ UiElementColorRole::SecondaryTextFg, "dialogsTextFg", []() -> QColor { return st::dialogsTextFg->c; }, &ForceOpaque },
		{ UiElementColorRole::SecondaryTextFg, "dialogsTextFgOver", []() -> QColor { return st::dialogsTextFgOver->c; }, &ForceOpaque },
		{ UiElementColorRole::SecondaryTextFg, "dialogsDateFg", []() -> QColor { return st::dialogsDateFg->c; }, &ForceOpaque },
		{ UiElementColorRole::SecondaryTextFg, "dialogsDateFgOver", []() -> QColor { return st::dialogsDateFgOver->c; }, &ForceOpaque },
		{ UiElementColorRole::SecondaryTextFg, "placeholderFg", []() -> QColor { return st::placeholderFg->c; }, &ForceOpaque },
		{ UiElementColorRole::SecondaryTextFg, "placeholderFgActive", []() -> QColor { return st::placeholderFgActive->c; }, &ForceOpaque },
		{ UiElementColorRole::SecondaryTextFg, "menuIconFg", []() -> QColor { return st::menuIconFg->c; }, &ForceOpaque },
		{ UiElementColorRole::SecondaryTextFg, "menuIconFgOver", []() -> QColor { return st::menuIconFgOver->c; }, &ForceOpaque },
		{ UiElementColorRole::SecondaryTextFg, "sideBarTextFg", []() -> QColor { return st::sideBarTextFg->c; }, &ForceOpaque },
		{ UiElementColorRole::SecondaryTextFg, "sideBarIconFg", []() -> QColor { return st::sideBarIconFg->c; }, &ForceOpaque },
		{ UiElementColorRole::SecondaryTextFg, "boxTitleAdditionalFg", []() -> QColor { return st::boxTitleAdditionalFg->c; }, &ForceOpaque },
		{ UiElementColorRole::SecondaryTextFg, "titleButtonFg", []() -> QColor { return st::titleButtonFg->c; }, &ForceOpaque },
		{ UiElementColorRole::SecondaryTextFg, "titleButtonFgActive", []() -> QColor { return st::titleButtonFgActive->c; }, &ForceOpaque },
		{ UiElementColorRole::SecondaryTextFg, "titleButtonCloseFg", []() -> QColor { return st::titleButtonCloseFg->c; }, &ForceOpaque },
		{ UiElementColorRole::SecondaryTextFg, "titleButtonCloseFgActive", []() -> QColor { return st::titleButtonCloseFgActive->c; }, &ForceOpaque },
		{ UiElementColorRole::SecondaryTextFg, "titleFg", []() -> QColor { return st::titleFg->c; }, &ForceOpaque },
		{ UiElementColorRole::SecondaryTextFg, "emojiPanHeaderFg", []() -> QColor { return st::emojiPanHeaderFg->c; }, &ForceOpaque },
		{ UiElementColorRole::SecondaryTextFg, "emojiIconFg", []() -> QColor { return st::emojiIconFg->c; }, &ForceOpaque },
		{ UiElementColorRole::SecondaryTextFg, "searchedBarFg", []() -> QColor { return st::searchedBarFg->c; }, &ForceOpaque },
		{ UiElementColorRole::SecondaryTextFg, "checkboxFg", []() -> QColor { return st::checkboxFg->c; }, &ForceOpaque },
	} };
	return kTargets;
}

[[nodiscard]] QColor CurrentRoleThemeColor(UiElementColorRole role) {
	switch (role) {
	case UiElementColorRole::FolderRailBg: return st::sideBarBg->c;
	case UiElementColorRole::SidebarBg: return st::dialogsBg->c;
	case UiElementColorRole::SidebarActiveBg: return st::dialogsBgActive->c;
	case UiElementColorRole::HeaderBg: return st::topBarBg->c;
	case UiElementColorRole::ComposerBg: return st::historyComposeAreaBg->c;
	case UiElementColorRole::IncomingBubbleBg: return st::msgInBg->c;
	case UiElementColorRole::OutgoingBubbleBg: return st::msgOutBg->c;
	case UiElementColorRole::ElevatedSurfaceBg: return st::menuBg->c;
	case UiElementColorRole::MutedSurfaceBg: return st::filterInputInactiveBg->c;
	case UiElementColorRole::AccentColor: return st::windowBgActive->c;
	case UiElementColorRole::PrimaryTextFg: return st::windowFg->c;
	case UiElementColorRole::SecondaryTextFg: return st::windowSubTextFg->c;
	}
	return st::windowBg->c;
}

void RepaintVisibleSubtree(QWidget *root, bool skipModals) {
	if (!root || !root->isVisible()) {
		return;
	}
	if (skipModals
		&& !root->property("sparkDockedSidebar").toBool()
		&& (root->property("sparkModalLayer").toBool()
			|| dynamic_cast<::Ui::LayerStackWidget*>(root) != nullptr
			|| dynamic_cast<::Ui::BoxContent*>(root) != nullptr
			|| dynamic_cast<::Ui::LayerWidget*>(root) != nullptr)) {
		return;
	}
	root->update();
	for (QObject *childObj : root->children()) {
		if (auto *child = qobject_cast<QWidget*>(childObj)) {
			if (child->isVisible() && !child->isWindow()) {
				RepaintVisibleSubtree(child, skipModals);
			}
		}
	}
}

void UpdateAllWindows() {
	if (!IsMainGuiThread() || !Core::IsAppLaunched()) {
		return;
	}
	Core::App().enumerateWindows([](not_null<Window::Controller*> window) {
		const auto widget = window->widget();
		if (!widget || !widget->isVisible() || widget->isMinimized()) {
			return;
		}
		RepaintVisibleSubtree(widget, false);
		widget->update();
	});
}

#endif // SPARK_DESKTOP_BUILD

struct ThemeState final {
	std::mutex mutex;
	QSettings store;
	bool initialized = false;
	bool subscribed = false;

	bool customColorsEnabled = false;
	std::array<std::optional<QColor>, SurfaceTheme::kRoleCount> roleColors;

	int surfaceGlassOpacity = kDefaultSurfaceGlassOpacity;
	int folderRailGlassOpacity = kDefaultFolderRailGlassOpacity;
	int sidebarGlassOpacity = kDefaultSidebarGlassOpacity;
	int headerGlassOpacity = kDefaultHeaderGlassOpacity;
	int chatGlassOpacity = kDefaultChatGlassOpacity;
	int composerGlassOpacity = kDefaultComposerGlassOpacity;
	ComposerStyle composerStyle = ComposerStyle::FloatingPill;

#if defined(SPARK_DESKTOP_BUILD)
	std::array<std::optional<QColor>, kPaletteTargetCount> baselineColors;
	std::array<std::optional<QColor>, kPaletteTargetCount> lastAppliedColors;
	rpl::event_stream<> changes;
	rpl::lifetime lifetime;
#endif // SPARK_DESKTOP_BUILD

	ThemeState()
	: store(SettingsFilePath(), QSettings::IniFormat) {
		store.beginGroup(QString::fromUtf8(kSettingsGroup));
	}
};

ThemeState &State() {
	static ThemeState instance;
	return instance;
}

#if defined(SPARK_DESKTOP_BUILD)

[[nodiscard]] int ResolveGlassOpacityForWidget(
		const QWidget *widget,
		const QWidget *topWin,
		const QPoint &offset,
		const QColor &baseTintColor,
		ThemeSurfaceKind surface) {
	switch (surface) {
	case ThemeSurfaceKind::FolderRail:
		return SurfaceTheme::folderRailGlassOpacityPercent();
	case ThemeSurfaceKind::Sidebar:
		return SurfaceTheme::sidebarGlassOpacityPercent();
	case ThemeSurfaceKind::Header:
		return SurfaceTheme::headerGlassOpacityPercent();
	case ThemeSurfaceKind::Chat:
		return SurfaceTheme::chatGlassOpacityPercent();
	case ThemeSurfaceKind::Composer:
		return SurfaceTheme::composerGlassOpacityPercent();
	case ThemeSurfaceKind::Generic:
		break;
	}
	if (widget && topWin) {
		if (baseTintColor == st::sideBarBg->c) {
			return SurfaceTheme::folderRailGlassOpacityPercent();
		}
		if (baseTintColor == st::historyComposeAreaBg->c
			|| baseTintColor == st::historyReplyBg->c) {
			return SurfaceTheme::composerGlassOpacityPercent();
		}
		if ((widget->height() > 0 && widget->height() <= 96 && offset.y() <= 64)
			|| baseTintColor == st::topBarBg->c
			|| baseTintColor == st::titleBg->c
			|| baseTintColor == st::titleBgActive->c
			|| baseTintColor == st::historyPinnedBg->c) {
			return SurfaceTheme::headerGlassOpacityPercent();
		}
		if ((offset.x() <= 120 && widget->width() < (topWin->width() * 2) / 3)
			|| baseTintColor == st::dialogsBg->c
			|| baseTintColor == st::dialogsBgOver->c) {
			return SurfaceTheme::sidebarGlassOpacityPercent();
		}
	}
	return SurfaceTheme::surfaceGlassOpacityPercent();
}

#endif // SPARK_DESKTOP_BUILD

} // namespace

void SurfaceTheme::ensureInitialized() {
	WallpaperEngine::ensureInitialized();
	auto &s = State();
	bool shouldSubscribe = false;
	{
		std::lock_guard lock(s.mutex);
		if (s.initialized) {
			return;
		}
		s.initialized = true;

		s.customColorsEnabled = s.store.value(
			QString::fromUtf8(kKeyCustomColorsEnabled),
			false).toBool();
		for (int i = 0; i < kRoleCount; ++i) {
			const auto role = RoleFromIndex(i);
			const auto key = QString::fromUtf8(kKeyColorPrefix)
				+ QString::fromUtf8(RoleKeySuffix(role));
			s.roleColors[i] = DecodeColor(s.store.value(key).toString());
		}

		// Backward-compatible v2 -> v3 fallback for newly split surfaces.
		s.surfaceGlassOpacity = std::clamp(
			s.store.value(QString::fromUtf8(kKeySurfaceGlassOpacity), kDefaultSurfaceGlassOpacity).toInt(),
			kMinGlassOpacityPercent,
			kMaxGlassOpacityPercent);
		s.sidebarGlassOpacity = std::clamp(
			s.store.value(QString::fromUtf8(kKeySidebarGlassOpacity), kDefaultSidebarGlassOpacity).toInt(),
			kMinGlassOpacityPercent,
			kMaxGlassOpacityPercent);
		s.headerGlassOpacity = std::clamp(
			s.store.value(QString::fromUtf8(kKeyHeaderGlassOpacity), kDefaultHeaderGlassOpacity).toInt(),
			kMinGlassOpacityPercent,
			kMaxGlassOpacityPercent);
		s.chatGlassOpacity = std::clamp(
			s.store.value(QString::fromUtf8(kKeyChatGlassOpacity), kDefaultChatGlassOpacity).toInt(),
			kMinGlassOpacityPercent,
			kMaxGlassOpacityPercent);
		s.folderRailGlassOpacity = std::clamp(
			s.store.value(
				QString::fromUtf8(kKeyFolderRailGlassOpacity),
				s.sidebarGlassOpacity).toInt(),
			kMinGlassOpacityPercent,
			kMaxGlassOpacityPercent);
		s.composerGlassOpacity = std::clamp(
			s.store.value(
				QString::fromUtf8(kKeyComposerGlassOpacity),
				std::max(kDefaultComposerGlassOpacity, s.surfaceGlassOpacity)).toInt(),
			kMinGlassOpacityPercent,
			kMaxGlassOpacityPercent);
		const int rawStyle = s.store.value(
			QString::fromUtf8(kKeyComposerStyle),
			static_cast<int>(ComposerStyle::FloatingPill)).toInt();
		s.composerStyle = (rawStyle == static_cast<int>(ComposerStyle::DockedBar))
			? ComposerStyle::DockedBar
			: ComposerStyle::FloatingPill;

		if (!s.subscribed) {
			s.subscribed = true;
			shouldSubscribe = true;
		}
	}

#if defined(SPARK_DESKTOP_BUILD)
	if (shouldSubscribe) {
		auto hook = [] {
			auto &st = State();
			WallpaperEngine::framesChanged(
			) | rpl::on_next([] {
				State().changes.fire({});
			}, st.lifetime);
			SparkSettings::changes(
			) | rpl::filter([](const QString &key) {
				return key == QStringLiteral("Power.BackupImported");
			}) | rpl::on_next([](const QString &) {
				SurfaceTheme::reloadFromStore();
			}, st.lifetime);
		};
		if (IsMainGuiThread()) {
			hook();
		} else {
			crl::on_main(std::move(hook));
		}
	}
#else
	Q_UNUSED(shouldSubscribe);
#endif
}

void SurfaceTheme::reloadFromStore() {
	{
		auto &s = State();
		std::lock_guard lock(s.mutex);
		s.store.sync();
		s.initialized = false;
	}
	WallpaperEngine::reloadFromStore();
	ensureInitialized();
	applyPaletteOverrides(true);
#if defined(SPARK_DESKTOP_BUILD)
	notifyChanged();
#endif
}

bool SurfaceTheme::customColorsEnabled() {
	ensureInitialized();
	auto &s = State();
	std::lock_guard lock(s.mutex);
	return s.customColorsEnabled;
}

void SurfaceTheme::setCustomColorsEnabled(bool value) {
	ensureInitialized();
	{
		auto &s = State();
		std::lock_guard lock(s.mutex);
		if (s.customColorsEnabled == value) {
			return;
		}
		s.customColorsEnabled = value;
		s.store.setValue(QString::fromUtf8(kKeyCustomColorsEnabled), value);
		s.store.sync();
	}
	applyPaletteOverrides(true);
#if defined(SPARK_DESKTOP_BUILD)
	notifyChanged();
#endif
}

std::optional<QColor> SurfaceTheme::elementColor(UiElementColorRole role) {
	ensureInitialized();
	auto &s = State();
	std::lock_guard lock(s.mutex);
	return s.roleColors[RoleIndex(role)];
}

void SurfaceTheme::setElementColor(
		UiElementColorRole role,
		std::optional<QColor> color) {
	ensureInitialized();
	{
		auto &s = State();
		std::lock_guard lock(s.mutex);
		const int idx = RoleIndex(role);
		if (s.roleColors[idx] == color) {
			return;
		}
		s.roleColors[idx] = color;
		const auto key = QString::fromUtf8(kKeyColorPrefix)
			+ QString::fromUtf8(RoleKeySuffix(role));
		if (color && color->isValid()) {
			s.store.setValue(key, EncodeColor(*color));
		} else {
			s.store.remove(key);
		}
		s.store.sync();
	}
	applyPaletteOverrides(true);
#if defined(SPARK_DESKTOP_BUILD)
	notifyChanged();
#endif
}

void SurfaceTheme::clearAllElementColors() {
	ensureInitialized();
	{
		auto &s = State();
		std::lock_guard lock(s.mutex);
		for (int i = 0; i < kRoleCount; ++i) {
			s.roleColors[i] = std::nullopt;
			const auto key = QString::fromUtf8(kKeyColorPrefix)
				+ QString::fromUtf8(RoleKeySuffix(RoleFromIndex(i)));
			s.store.remove(key);
		}
		s.store.sync();
	}
	applyPaletteOverrides(true);
#if defined(SPARK_DESKTOP_BUILD)
	notifyChanged();
#endif
}

void SurfaceTheme::previewElementColorLive(
		UiElementColorRole role,
		std::optional<QColor> color,
		bool customEnabled) {
	ensureInitialized();
	{
		auto &s = State();
		std::lock_guard lock(s.mutex);
		s.roleColors[RoleIndex(role)] = color;
		s.customColorsEnabled = customEnabled;
	}
	applyPaletteOverrides(true);
#if defined(SPARK_DESKTOP_BUILD)
	notifyChanged();
#endif
}

void SurfaceTheme::commitElementColorState(
		UiElementColorRole role,
		std::optional<QColor> color,
		bool customEnabled) {
	ensureInitialized();
	{
		auto &s = State();
		std::lock_guard lock(s.mutex);
		s.roleColors[RoleIndex(role)] = color;
		s.customColorsEnabled = customEnabled;
		const auto key = QString::fromUtf8(kKeyColorPrefix)
			+ QString::fromUtf8(RoleKeySuffix(role));
		if (color && color->isValid()) {
			s.store.setValue(key, EncodeColor(*color));
		} else {
			s.store.remove(key);
		}
		s.store.setValue(QString::fromUtf8(kKeyCustomColorsEnabled), customEnabled);
		s.store.sync();
	}
	applyPaletteOverrides(true);
#if defined(SPARK_DESKTOP_BUILD)
	notifyChanged();
#endif
}

void SurfaceTheme::applyPaletteBatch(
		const std::array<std::optional<QColor>, kRoleCount> &colors,
		bool enableCustomColors) {
	ensureInitialized();
	{
		auto &s = State();
		std::lock_guard lock(s.mutex);
		s.customColorsEnabled = enableCustomColors;
		s.store.setValue(QString::fromUtf8(kKeyCustomColorsEnabled), enableCustomColors);
		for (int i = 0; i < kRoleCount; ++i) {
			s.roleColors[i] = colors[i];
			const auto key = QString::fromUtf8(kKeyColorPrefix)
				+ QString::fromUtf8(RoleKeySuffix(RoleFromIndex(i)));
			if (colors[i] && colors[i]->isValid()) {
				s.store.setValue(key, EncodeColor(*colors[i]));
			} else {
				s.store.remove(key);
			}
		}
		s.store.sync();
	}
	applyPaletteOverrides(true);
#if defined(SPARK_DESKTOP_BUILD)
	notifyChanged();
#endif
}

void SurfaceTheme::applyPaletteOverrides(bool notifyNow) {
	ensureInitialized();
#if defined(SPARK_DESKTOP_BUILD)
	if (!IsMainGuiThread()) {
		crl::on_main([notifyNow] {
			SurfaceTheme::applyPaletteOverrides(notifyNow);
		});
		return;
	}

	auto &s = State();
	bool enabled = false;
	std::array<std::optional<QColor>, kRoleCount> colors;
	{
		std::lock_guard lock(s.mutex);
		enabled = s.customColorsEnabled;
		colors = s.roleColors;
	}

	const auto &targets = PaletteTargets();

	if (!notifyNow) {
		bool themeReloaded = false;
		bool anyApplied = false;
		for (size_t i = 0; i < targets.size(); ++i) {
			if (!s.baselineColors[i].has_value()) {
				themeReloaded = true;
				break;
			}
			if (s.lastAppliedColors[i].has_value()) {
				anyApplied = true;
				if (targets[i].readDefault() != *s.lastAppliedColors[i]) {
					themeReloaded = true;
					break;
				}
			}
		}
		if (!anyApplied) {
			themeReloaded = true;
		}
		if (themeReloaded) {
			for (size_t i = 0; i < targets.size(); ++i) {
				s.baselineColors[i] = targets[i].readDefault();
				s.lastAppliedColors[i] = std::nullopt;
			}
		}
	} else {
		bool hasAllBaselines = true;
		for (size_t i = 0; i < targets.size(); ++i) {
			if (!s.baselineColors[i].has_value()) {
				hasAllBaselines = false;
				break;
			}
		}
		if (!hasAllBaselines) {
			for (size_t i = 0; i < targets.size(); ++i) {
				s.baselineColors[i] = targets[i].readDefault();
			}
		} else {
			for (size_t i = 0; i < targets.size(); ++i) {
				const auto &base = *s.baselineColors[i];
				style::main_palette::setColor(
					QLatin1String(targets[i].key),
					uchar(base.red()),
					uchar(base.green()),
					uchar(base.blue()),
					uchar(base.alpha()));
			}
		}
		for (auto &entry : s.lastAppliedColors) {
			entry = std::nullopt;
		}
	}

	if (enabled) {
		// Fallback inheritance when a new v3 role is not explicitly overridden:
		// FolderRailBg -> HeaderBg, ElevatedSurfaceBg -> SidebarBg.
		const auto effectiveColorForRole = [&](UiElementColorRole role) -> std::optional<QColor> {
			if (const auto direct = colors[RoleIndex(role)]; direct && direct->isValid()) {
				return direct;
			}
			if (role == UiElementColorRole::FolderRailBg) {
				return colors[RoleIndex(UiElementColorRole::HeaderBg)];
			}
			if (role == UiElementColorRole::ElevatedSurfaceBg) {
				return colors[RoleIndex(UiElementColorRole::SidebarBg)];
			}
			return std::nullopt;
		};

		for (size_t i = 0; i < targets.size(); ++i) {
			const auto roleColor = effectiveColorForRole(targets[i].role);
			if (!roleColor || !roleColor->isValid()) {
				continue;
			}
			const auto resolved = targets[i].derive(*roleColor);
			style::main_palette::setColor(
				QLatin1String(targets[i].key),
				uchar(resolved.red()),
				uchar(resolved.green()),
				uchar(resolved.blue()),
				uchar(resolved.alpha()));
			s.lastAppliedColors[i] = resolved;
		}
	}

	if (notifyNow) {
		style::internal::ResetIcons();
		style::NotifyPaletteChanged();
		UpdateAllWindows();
	}
#else
	Q_UNUSED(notifyNow);
#endif
}

int SurfaceTheme::surfaceGlassOpacityPercent() {
	ensureInitialized();
	auto &s = State();
	std::lock_guard lock(s.mutex);
	return s.surfaceGlassOpacity;
}

void SurfaceTheme::setSurfaceGlassOpacityPercent(int percent) {
	ensureInitialized();
	const int clamped = std::clamp(percent, kMinGlassOpacityPercent, kMaxGlassOpacityPercent);
	{
		auto &s = State();
		std::lock_guard lock(s.mutex);
		if (s.surfaceGlassOpacity == clamped) {
			return;
		}
		s.surfaceGlassOpacity = clamped;
		s.store.setValue(QString::fromUtf8(kKeySurfaceGlassOpacity), clamped);
		s.store.sync();
	}
#if defined(SPARK_DESKTOP_BUILD)
	notifyChanged();
#endif
}

int SurfaceTheme::folderRailGlassOpacityPercent() {
	ensureInitialized();
	auto &s = State();
	std::lock_guard lock(s.mutex);
	return s.folderRailGlassOpacity;
}

void SurfaceTheme::setFolderRailGlassOpacityPercent(int percent) {
	ensureInitialized();
	const int clamped = std::clamp(percent, kMinGlassOpacityPercent, kMaxGlassOpacityPercent);
	{
		auto &s = State();
		std::lock_guard lock(s.mutex);
		if (s.folderRailGlassOpacity == clamped) {
			return;
		}
		s.folderRailGlassOpacity = clamped;
		s.store.setValue(QString::fromUtf8(kKeyFolderRailGlassOpacity), clamped);
		s.store.sync();
	}
#if defined(SPARK_DESKTOP_BUILD)
	notifyChanged();
#endif
}

int SurfaceTheme::sidebarGlassOpacityPercent() {
	ensureInitialized();
	auto &s = State();
	std::lock_guard lock(s.mutex);
	return s.sidebarGlassOpacity;
}

void SurfaceTheme::setSidebarGlassOpacityPercent(int percent) {
	ensureInitialized();
	const int clamped = std::clamp(percent, kMinGlassOpacityPercent, kMaxGlassOpacityPercent);
	{
		auto &s = State();
		std::lock_guard lock(s.mutex);
		if (s.sidebarGlassOpacity == clamped) {
			return;
		}
		s.sidebarGlassOpacity = clamped;
		s.store.setValue(QString::fromUtf8(kKeySidebarGlassOpacity), clamped);
		s.store.sync();
	}
#if defined(SPARK_DESKTOP_BUILD)
	notifyChanged();
#endif
}

int SurfaceTheme::headerGlassOpacityPercent() {
	ensureInitialized();
	auto &s = State();
	std::lock_guard lock(s.mutex);
	return s.headerGlassOpacity;
}

void SurfaceTheme::setHeaderGlassOpacityPercent(int percent) {
	ensureInitialized();
	const int clamped = std::clamp(percent, kMinGlassOpacityPercent, kMaxGlassOpacityPercent);
	{
		auto &s = State();
		std::lock_guard lock(s.mutex);
		if (s.headerGlassOpacity == clamped) {
			return;
		}
		s.headerGlassOpacity = clamped;
		s.store.setValue(QString::fromUtf8(kKeyHeaderGlassOpacity), clamped);
		s.store.sync();
	}
#if defined(SPARK_DESKTOP_BUILD)
	notifyChanged();
#endif
}

int SurfaceTheme::chatGlassOpacityPercent() {
	ensureInitialized();
	auto &s = State();
	std::lock_guard lock(s.mutex);
	return s.chatGlassOpacity;
}

void SurfaceTheme::setChatGlassOpacityPercent(int percent) {
	ensureInitialized();
	const int clamped = std::clamp(percent, kMinGlassOpacityPercent, kMaxGlassOpacityPercent);
	{
		auto &s = State();
		std::lock_guard lock(s.mutex);
		if (s.chatGlassOpacity == clamped) {
			return;
		}
		s.chatGlassOpacity = clamped;
		s.store.setValue(QString::fromUtf8(kKeyChatGlassOpacity), clamped);
		s.store.sync();
	}
#if defined(SPARK_DESKTOP_BUILD)
	notifyChanged();
#endif
}

int SurfaceTheme::composerGlassOpacityPercent() {
	ensureInitialized();
	auto &s = State();
	std::lock_guard lock(s.mutex);
	return s.composerGlassOpacity;
}

void SurfaceTheme::setComposerGlassOpacityPercent(int percent) {
	ensureInitialized();
	const int clamped = std::clamp(percent, kMinGlassOpacityPercent, kMaxGlassOpacityPercent);
	{
		auto &s = State();
		std::lock_guard lock(s.mutex);
		if (s.composerGlassOpacity == clamped) {
			return;
		}
		s.composerGlassOpacity = clamped;
		s.store.setValue(QString::fromUtf8(kKeyComposerGlassOpacity), clamped);
		s.store.sync();
	}
#if defined(SPARK_DESKTOP_BUILD)
	notifyChanged();
#endif
}

ComposerStyle SurfaceTheme::composerStyle() {
	ensureInitialized();
	auto &s = State();
	std::lock_guard lock(s.mutex);
	return s.composerStyle;
}

void SurfaceTheme::setComposerStyle(ComposerStyle style) {
	ensureInitialized();
	{
		auto &s = State();
		std::lock_guard lock(s.mutex);
		if (s.composerStyle == style) {
			return;
		}
		s.composerStyle = style;
		s.store.setValue(QString::fromUtf8(kKeyComposerStyle), static_cast<int>(style));
		s.store.sync();
	}
#if defined(SPARK_DESKTOP_BUILD)
	notifyChanged();
#endif
}

double SurfaceTheme::contrastRatio(const QColor &fg, const QColor &bg) {
	const double l1 = RelativeLuminance(fg);
	const double l2 = RelativeLuminance(bg);
	const double lighter = std::max(l1, l2);
	const double darker = std::min(l1, l2);
	return (lighter + 0.05) / (darker + 0.05);
}

QColor SurfaceTheme::resolvedRoleColor(UiElementColorRole role) {
	if (customColorsEnabled()) {
		if (const auto custom = elementColor(role); custom && custom->isValid()) {
			return *custom;
		}
	}
#if defined(SPARK_DESKTOP_BUILD)
	return CurrentRoleThemeColor(role);
#else
	return QColor(0x1E, 0x1F, 0x22);
#endif
}

std::optional<ContrastWarning> SurfaceTheme::checkReadabilityWarning() {
	if (!customColorsEnabled()) {
		return std::nullopt;
	}
	const QColor fg = resolvedRoleColor(UiElementColorRole::PrimaryTextFg);
	struct PairCheck {
		UiElementColorRole bgRole;
		const char *en;
		const char *ru;
		const char *de;
	};
	static constexpr std::array<PairCheck, 5> kChecks = { {
		{ UiElementColorRole::SidebarBg, "Sidebar", "Список чатов", "Seitenleiste" },
		{ UiElementColorRole::ComposerBg, "Composer", "Поле ввода", "Eingabefeld" },
		{ UiElementColorRole::ElevatedSurfaceBg, "Menus & Modals", "Меню и окна", "Menüs & Dialoge" },
		{ UiElementColorRole::IncomingBubbleBg, "Incoming Bubbles", "Входящие сообщения", "Eingehende Nachrichten" },
		{ UiElementColorRole::OutgoingBubbleBg, "Outgoing Bubbles", "Исходящие сообщения", "Ausgehende Nachrichten" },
	} };

	double worst = 21.0;
	QString worstName;
	for (const auto &chk : kChecks) {
		const QColor bg = resolvedRoleColor(chk.bgRole);
		const double ratio = contrastRatio(fg, bg);
		if (ratio < worst) {
			worst = ratio;
			worstName = Spark::Tr(chk.en, chk.ru, chk.de);
		}
	}
	if (worst < kMinReadableContrast) {
		return ContrastWarning{ worstName, worst };
	}
	return std::nullopt;
}

void SurfaceTheme::resetToSafeTheme() {
	ensureInitialized();
	{
		auto &s = State();
		std::lock_guard lock(s.mutex);
		s.customColorsEnabled = false;
		s.store.setValue(QString::fromUtf8(kKeyCustomColorsEnabled), false);
		for (int i = 0; i < kRoleCount; ++i) {
			s.roleColors[i] = std::nullopt;
			const auto key = QString::fromUtf8(kKeyColorPrefix)
				+ QString::fromUtf8(RoleKeySuffix(RoleFromIndex(i)));
			s.store.remove(key);
		}
		s.surfaceGlassOpacity = kDefaultSurfaceGlassOpacity;
		s.folderRailGlassOpacity = kDefaultFolderRailGlassOpacity;
		s.sidebarGlassOpacity = kDefaultSidebarGlassOpacity;
		s.headerGlassOpacity = kDefaultHeaderGlassOpacity;
		s.chatGlassOpacity = kDefaultChatGlassOpacity;
		s.composerGlassOpacity = kDefaultComposerGlassOpacity;
		s.store.setValue(QString::fromUtf8(kKeySurfaceGlassOpacity), s.surfaceGlassOpacity);
		s.store.setValue(QString::fromUtf8(kKeyFolderRailGlassOpacity), s.folderRailGlassOpacity);
		s.store.setValue(QString::fromUtf8(kKeySidebarGlassOpacity), s.sidebarGlassOpacity);
		s.store.setValue(QString::fromUtf8(kKeyHeaderGlassOpacity), s.headerGlassOpacity);
		s.store.setValue(QString::fromUtf8(kKeyChatGlassOpacity), s.chatGlassOpacity);
		s.store.setValue(QString::fromUtf8(kKeyComposerGlassOpacity), s.composerGlassOpacity);
		s.store.sync();
	}
	applyPaletteOverrides(true);
#if defined(SPARK_DESKTOP_BUILD)
	notifyChanged();
#endif
}

std::optional<std::array<std::optional<QColor>, SurfaceTheme::kRoleCount>>
SurfaceTheme::extractMagicPalette(const QImage &src) {
	if (src.isNull() || src.width() <= 0 || src.height() <= 0) {
		return std::nullopt;
	}
	struct ColorBucket final {
		double weight = 0.0;
		double vibrantWeight = 0.0;
		double sumR = 0.0;
		double sumG = 0.0;
		double sumB = 0.0;
		int count = 0;
	};
	constexpr int kSampleSize = 64;
	constexpr int kHueBins = 24;
	constexpr int kSatBins = 4;
	constexpr int kLightBins = 4;
	constexpr int kTotalBins = kHueBins * kSatBins * kLightBins;

	const QImage small = src.scaled(
		kSampleSize,
		kSampleSize,
		Qt::IgnoreAspectRatio,
		Qt::SmoothTransformation
	).convertToFormat(QImage::Format_RGB32);
	if (small.isNull()) {
		return std::nullopt;
	}
	std::array<ColorBucket, kTotalBins> buckets{};
	for (int y = 0; y < small.height(); ++y) {
		const auto *row = reinterpret_cast<const QRgb*>(small.constScanLine(y));
		for (int x = 0; x < small.width(); ++x) {
			const QRgb px = row[x];
			const int r = qRed(px);
			const int g = qGreen(px);
			const int b = qBlue(px);
			const QColor c(r, g, b);
			int hue = c.hslHue();
			int sat = c.hslSaturation();
			const int light = c.lightness();
			if (hue < 0) {
				hue = 0;
				sat = 0;
			}
			const int hBin = std::clamp(hue / 15, 0, kHueBins - 1);
			const int sBin = std::clamp((sat * kSatBins) / 256, 0, kSatBins - 1);
			const int lBin = std::clamp((light * kLightBins) / 256, 0, kLightBins - 1);
			const int idx = (hBin * kSatBins + sBin) * kLightBins + lBin;
			const double sNorm = sat / 255.0;
			const double lNorm = light / 255.0;
			const double lScore = std::max(0.0, 1.0 - std::abs(lNorm - 0.52) * 2.1);
			const double vib = (sNorm * sNorm) * (0.25 + 0.75 * lScore);
			auto &bucket = buckets[idx];
			bucket.count += 1;
			bucket.weight += 1.0;
			bucket.vibrantWeight += vib;
			bucket.sumR += r;
			bucket.sumG += g;
			bucket.sumB += b;
		}
	}

	auto bucketColor = [](const ColorBucket &b) -> QColor {
		if (b.count <= 0) {
			return QColor(56, 189, 248);
		}
		return QColor(
			std::clamp(int(std::lround(b.sumR / b.count)), 0, 255),
			std::clamp(int(std::lround(b.sumG / b.count)), 0, 255),
			std::clamp(int(std::lround(b.sumB / b.count)), 0, 255));
	};

	int bestAccentIdx = -1;
	double bestAccentScore = -1.0;
	int bestDominantIdx = -1;
	double bestDominantWeight = -1.0;
	for (int i = 0; i < kTotalBins; ++i) {
		const auto &b = buckets[i];
		if (b.count <= 0) {
			continue;
		}
		if (b.count >= 4 && b.vibrantWeight > bestAccentScore) {
			bestAccentScore = b.vibrantWeight;
			bestAccentIdx = i;
		}
		const int sBin = (i / kLightBins) % kSatBins;
		if (sBin >= 1 && b.count >= 12 && b.weight > bestDominantWeight) {
			bestDominantWeight = b.weight;
			bestDominantIdx = i;
		}
	}
	if (bestAccentIdx < 0) {
		for (int i = 0; i < kTotalBins; ++i) {
			if (buckets[i].count > 0 && buckets[i].weight > bestAccentScore) {
				bestAccentScore = buckets[i].weight;
				bestAccentIdx = i;
			}
		}
	}

	const QColor accentSample = (bestAccentIdx >= 0)
		? bucketColor(buckets[bestAccentIdx])
		: QColor(88, 101, 242);
	int accentH = accentSample.hslHue();
	int accentS = accentSample.hslSaturation();
	if (accentH < 0 || accentS < 36 || bestAccentScore < 1.5) {
		accentH = 215;
		accentS = 145;
	} else {
		accentH = ((accentH % 360) + 360) % 360;
	}

	int bgH = accentH;
	int domSat = accentS;
	if (bestDominantIdx >= 0) {
		const QColor domSample = bucketColor(buckets[bestDominantIdx]);
		if (domSample.hslHue() >= 0) {
			bgH = ((domSample.hslHue() % 360) + 360) % 360;
			domSat = domSample.hslSaturation();
		}
	}

#if defined(SPARK_DESKTOP_BUILD)
	const bool nightMode = Window::Theme::IsNightMode();
#else
	const bool nightMode = true;
#endif
	std::array<std::optional<QColor>, kRoleCount> out;
	const auto makeHsl = [](int h, int s, int l) -> QColor {
		return QColor::fromHsl(
			((h % 360) + 360) % 360,
			std::clamp(s, 0, 255),
			std::clamp(l, 0, 255)).toRgb();
	};

	if (nightMode) {
		const int bgSat = std::clamp(domSat / 5, 12, 42);
		const int resolvedAccentS = std::clamp(accentS, 110, 200);
		out[RoleIndex(UiElementColorRole::FolderRailBg)] = makeHsl(bgH, bgSat, 20);
		out[RoleIndex(UiElementColorRole::HeaderBg)] = makeHsl(bgH, bgSat, 24);
		out[RoleIndex(UiElementColorRole::SidebarBg)] = makeHsl(bgH, bgSat, 30);
		out[RoleIndex(UiElementColorRole::ComposerBg)] = makeHsl(bgH, bgSat, 34);
		out[RoleIndex(UiElementColorRole::ElevatedSurfaceBg)] = makeHsl(bgH, bgSat, 26);
		out[RoleIndex(UiElementColorRole::MutedSurfaceBg)] = makeHsl(bgH, bgSat, 40);
		out[RoleIndex(UiElementColorRole::IncomingBubbleBg)] = makeHsl(bgH, std::clamp(bgSat + 6, 16, 52), 42);
		out[RoleIndex(UiElementColorRole::SidebarActiveBg)] = makeHsl(accentH, std::clamp(bgSat + 22, 34, 88), 54);
		out[RoleIndex(UiElementColorRole::OutgoingBubbleBg)] = makeHsl(accentH, std::clamp(resolvedAccentS / 2, 48, 118), 64);
		out[RoleIndex(UiElementColorRole::AccentColor)] = makeHsl(accentH, resolvedAccentS, 162);
		out[RoleIndex(UiElementColorRole::PrimaryTextFg)] = makeHsl(bgH, 16, 240);
		out[RoleIndex(UiElementColorRole::SecondaryTextFg)] = makeHsl(bgH, 18, 162);
	} else {
		const int bgSat = std::clamp(domSat / 5, 10, 38);
		const int resolvedAccentS = std::clamp(accentS, 110, 195);
		out[RoleIndex(UiElementColorRole::FolderRailBg)] = makeHsl(bgH, bgSat, 232);
		out[RoleIndex(UiElementColorRole::HeaderBg)] = makeHsl(bgH, bgSat, 238);
		out[RoleIndex(UiElementColorRole::SidebarBg)] = makeHsl(bgH, bgSat, 246);
		out[RoleIndex(UiElementColorRole::ComposerBg)] = makeHsl(bgH, bgSat, 248);
		out[RoleIndex(UiElementColorRole::ElevatedSurfaceBg)] = makeHsl(bgH, bgSat, 250);
		out[RoleIndex(UiElementColorRole::MutedSurfaceBg)] = makeHsl(bgH, bgSat, 236);
		out[RoleIndex(UiElementColorRole::IncomingBubbleBg)] = makeHsl(bgH, bgSat, 252);
		out[RoleIndex(UiElementColorRole::SidebarActiveBg)] = makeHsl(accentH, std::clamp(resolvedAccentS / 2, 48, 118), 220);
		out[RoleIndex(UiElementColorRole::OutgoingBubbleBg)] = makeHsl(accentH, std::clamp(resolvedAccentS / 2, 56, 130), 226);
		out[RoleIndex(UiElementColorRole::AccentColor)] = makeHsl(accentH, resolvedAccentS, 114);
		out[RoleIndex(UiElementColorRole::PrimaryTextFg)] = makeHsl(bgH, 20, 28);
		out[RoleIndex(UiElementColorRole::SecondaryTextFg)] = makeHsl(bgH, 16, 98);
	}
	return out;
}

QByteArray SurfaceTheme::exportThemeToJsonBytes() {
	ensureInitialized();
	QJsonObject root;
	root.insert(QStringLiteral("format"), QStringLiteral("sparktheme"));
	root.insert(QStringLiteral("version"), 3);
	root.insert(QStringLiteral("customColorsEnabled"), customColorsEnabled());

	QJsonObject colorsObj;
	for (int i = 0; i < kRoleCount; ++i) {
		const auto role = RoleFromIndex(i);
		if (const auto color = elementColor(role); color && color->isValid()) {
			colorsObj.insert(QString::fromUtf8(RoleKeySuffix(role)), EncodeColor(*color));
		}
	}
	root.insert(QStringLiteral("elementColors"), colorsObj);
	root.insert(QStringLiteral("wallpaperEnabled"), WallpaperEngine::enabled());
	const QString wpPath = WallpaperEngine::path();
	if (!wpPath.isEmpty()) {
		root.insert(QStringLiteral("wallpaperPath"), wpPath);
	}
	root.insert(QStringLiteral("wallpaperDimPercent"), WallpaperEngine::dimPercent());
	root.insert(QStringLiteral("wallpaperBlurRadius"), WallpaperEngine::blurRadius());
	root.insert(QStringLiteral("wallpaperFitMode"), static_cast<int>(WallpaperEngine::fitMode()));
	root.insert(QStringLiteral("wallpaperAspectPreset"), static_cast<int>(WallpaperEngine::aspectPreset()));
	root.insert(QStringLiteral("wallpaperScope"), static_cast<int>(WallpaperEngine::scope()));
	root.insert(QStringLiteral("wallpaperZoomPercent"), WallpaperEngine::zoomPercent());
	root.insert(QStringLiteral("wallpaperOffsetXPercent"), WallpaperEngine::offsetXPercent());
	root.insert(QStringLiteral("wallpaperOffsetYPercent"), WallpaperEngine::offsetYPercent());
	root.insert(QStringLiteral("wallpaperAmbientMargins"), WallpaperEngine::ambientMargins());
	root.insert(QStringLiteral("surfaceGlassOpacityPercent"), surfaceGlassOpacityPercent());
	root.insert(QStringLiteral("folderRailGlassOpacityPercent"), folderRailGlassOpacityPercent());
	root.insert(QStringLiteral("sidebarGlassOpacityPercent"), sidebarGlassOpacityPercent());
	root.insert(QStringLiteral("headerGlassOpacityPercent"), headerGlassOpacityPercent());
	root.insert(QStringLiteral("chatGlassOpacityPercent"), chatGlassOpacityPercent());
	root.insert(QStringLiteral("composerGlassOpacityPercent"), composerGlassOpacityPercent());
	root.insert(
		QStringLiteral("composerStyle"),
		composerStyle() == ComposerStyle::DockedBar
			? QStringLiteral("docked")
			: QStringLiteral("floating"));
	return QJsonDocument(root).toJson(QJsonDocument::Indented);
}

bool SurfaceTheme::importThemeFromJsonBytes(
		const QByteArray &bytes,
		QString *outMessage) {
	ensureInitialized();
	QJsonParseError parseError{};
	const auto doc = QJsonDocument::fromJson(bytes, &parseError);
	if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
		if (outMessage) {
			*outMessage = Spark::Tr(
				"Invalid JSON theme file.",
				"Некорректный JSON-файл темы.",
				"Ungültige JSON-Designdatei.");
		}
		return false;
	}

	QJsonObject obj = doc.object();
	if (obj.contains(QStringLiteral("themeStudio"))
		&& obj.value(QStringLiteral("themeStudio")).isObject()) {
		obj = obj.value(QStringLiteral("themeStudio")).toObject();
	}

	const bool looksLikeTheme =
		(obj.value(QStringLiteral("format")).toString() == QStringLiteral("sparktheme"))
		|| obj.contains(QStringLiteral("elementColors"))
		|| obj.contains(QStringLiteral("customColorsEnabled"))
		|| obj.contains(QStringLiteral("wallpaperDimPercent"))
		|| obj.contains(QStringLiteral("sidebarGlassOpacityPercent"))
		|| obj.contains(QStringLiteral("composerStyle"));
	if (!looksLikeTheme) {
		if (outMessage) {
			*outMessage = Spark::Tr(
				"File does not contain Spark theme settings.",
				"Файл не содержит настроек темы Spark.",
				"Datei enthält keine Spark-Designeinstellungen.");
		}
		return false;
	}

	QString wallpaperWarning;
	{
		auto &s = State();
		std::lock_guard lock(s.mutex);

		if (const auto v = obj.value(QStringLiteral("customColorsEnabled")); v.isBool()) {
			s.customColorsEnabled = v.toBool();
			s.store.setValue(QString::fromUtf8(kKeyCustomColorsEnabled), s.customColorsEnabled);
		}
		if (const auto colorsVal = obj.value(QStringLiteral("elementColors")); colorsVal.isObject()) {
			const auto co = colorsVal.toObject();
			for (int i = 0; i < kRoleCount; ++i) {
				const auto role = RoleFromIndex(i);
				const auto nameKey = QString::fromUtf8(RoleKeySuffix(role));
				const auto numKey = QString::number(i);
				std::optional<QColor> parsed;
				if (const auto cv = co.value(nameKey); cv.isString()) {
					parsed = DecodeColor(cv.toString());
				} else if (const auto nv = co.value(numKey); nv.isString()) {
					parsed = DecodeColor(nv.toString());
				}
				s.roleColors[i] = parsed;
				const auto storeKey = QString::fromUtf8(kKeyColorPrefix) + nameKey;
				if (parsed && parsed->isValid()) {
					s.store.setValue(storeKey, EncodeColor(*parsed));
				} else {
					s.store.remove(storeKey);
				}
			}
		}

		const auto readOpacity = [&](const char *jsonKey, const char *iniKey, int &field, int fallback) {
			if (const auto v = obj.value(QString::fromUtf8(jsonKey)); v.isDouble()) {
				field = std::clamp(v.toInt(), kMinGlassOpacityPercent, kMaxGlassOpacityPercent);
				s.store.setValue(QString::fromUtf8(iniKey), field);
			} else if (fallback >= kMinGlassOpacityPercent) {
				field = std::clamp(fallback, kMinGlassOpacityPercent, kMaxGlassOpacityPercent);
				s.store.setValue(QString::fromUtf8(iniKey), field);
			}
		};
		readOpacity("surfaceGlassOpacityPercent", kKeySurfaceGlassOpacity, s.surfaceGlassOpacity, -1);
		readOpacity("sidebarGlassOpacityPercent", kKeySidebarGlassOpacity, s.sidebarGlassOpacity, -1);
		readOpacity("headerGlassOpacityPercent", kKeyHeaderGlassOpacity, s.headerGlassOpacity, -1);
		readOpacity("chatGlassOpacityPercent", kKeyChatGlassOpacity, s.chatGlassOpacity, -1);
		readOpacity("folderRailGlassOpacityPercent", kKeyFolderRailGlassOpacity, s.folderRailGlassOpacity, s.sidebarGlassOpacity);
		readOpacity("composerGlassOpacityPercent", kKeyComposerGlassOpacity, s.composerGlassOpacity, s.surfaceGlassOpacity);

		if (const auto cs = obj.value(QStringLiteral("composerStyle")); cs.isString()) {
			s.composerStyle = (cs.toString().compare(QStringLiteral("docked"), Qt::CaseInsensitive) == 0)
				? ComposerStyle::DockedBar
				: ComposerStyle::FloatingPill;
			s.store.setValue(QString::fromUtf8(kKeyComposerStyle), static_cast<int>(s.composerStyle));
		}
		s.store.sync();
	}

	if (const auto v = obj.value(QStringLiteral("wallpaperDimPercent")); v.isDouble()) {
		WallpaperEngine::setDimPercent(v.toInt());
	}
	if (const auto v = obj.value(QStringLiteral("wallpaperBlurRadius")); v.isDouble()) {
		WallpaperEngine::setBlurRadius(v.toInt());
	}
	if (const auto v = obj.value(QStringLiteral("wallpaperFitMode")); v.isDouble()) {
		WallpaperEngine::setFitMode(static_cast<WallpaperFitMode>(v.toInt()));
	}
	if (const auto v = obj.value(QStringLiteral("wallpaperAspectPreset")); v.isDouble()) {
		WallpaperEngine::setAspectPreset(static_cast<WallpaperAspectPreset>(v.toInt()));
	}
	if (const auto v = obj.value(QStringLiteral("wallpaperScope")); v.isDouble()) {
		WallpaperEngine::setScope(static_cast<WallpaperScope>(v.toInt()));
	}
	if (const auto v = obj.value(QStringLiteral("wallpaperZoomPercent")); v.isDouble()) {
		WallpaperEngine::setZoomPercent(v.toInt());
	}
	if (const auto v = obj.value(QStringLiteral("wallpaperOffsetXPercent")); v.isDouble()) {
		WallpaperEngine::setOffsetXPercent(v.toInt());
	}
	if (const auto v = obj.value(QStringLiteral("wallpaperOffsetYPercent")); v.isDouble()) {
		WallpaperEngine::setOffsetYPercent(v.toInt());
	}
	if (const auto v = obj.value(QStringLiteral("wallpaperAmbientMargins")); v.isBool()) {
		WallpaperEngine::setAmbientMargins(v.toBool());
	}

	const auto wpPathVal = obj.value(QStringLiteral("wallpaperPath"));
	const auto wpEnabledVal = obj.value(QStringLiteral("wallpaperEnabled"));
	if (wpPathVal.isString()) {
		const auto importedPath = wpPathVal.toString().trimmed();
		if (!importedPath.isEmpty()) {
			const bool wantEnable = wpEnabledVal.isBool() ? wpEnabledVal.toBool() : true;
			QString wpErr;
			if (!WallpaperEngine::setPathValidated(importedPath, wantEnable, &wpErr)) {
				wallpaperWarning = wpErr;
			}
		} else if (wpEnabledVal.isBool() && !wpEnabledVal.toBool()) {
			WallpaperEngine::clearWallpaper();
		}
	} else if (wpEnabledVal.isBool()) {
		WallpaperEngine::setEnabled(wpEnabledVal.toBool());
	}

	applyPaletteOverrides(true);
#if defined(SPARK_DESKTOP_BUILD)
	notifyChanged();
#endif

	if (outMessage) {
		*outMessage = wallpaperWarning.isEmpty()
			? Spark::Tr(
				"Theme imported successfully.",
				"Тема успешно импортирована.",
				"Design erfolgreich importiert.")
			: Spark::Tr(
				"Theme colors imported (wallpaper skipped: %1).",
				"Цвета темы импортированы (обои пропущены: %1).",
				"Designfarben importiert (Hintergrund übersprungen: %1).")
				.arg(wallpaperWarning);
	}
	return true;
}

bool SurfaceTheme::paintBehindWidget(
		QPainter &p,
		const QWidget *widget,
		const QRect &clip,
		const QColor &baseTintColor,
		bool applySurfaceGlassTint,
		ThemeSurfaceKind surface) {
#if !defined(SPARK_DESKTOP_BUILD)
	Q_UNUSED(p);
	Q_UNUSED(widget);
	Q_UNUSED(clip);
	Q_UNUSED(baseTintColor);
	Q_UNUSED(applySurfaceGlassTint);
	Q_UNUSED(surface);
	return false;
#else
	if (!WallpaperEngine::hasActiveWallpaper()
		|| SparkSettings::streamerMode()
		|| !widget
		|| clip.isEmpty()) {
		return false;
	}
	const auto *topWin = widget->window();
	if (!topWin || topWin->size().isEmpty()) {
		return false;
	}
	if (topWin->windowType() == Qt::Popup || topWin->windowType() == Qt::ToolTip) {
		return false;
	}
	for (const QWidget *cursor = widget; cursor && cursor != topWin; cursor = cursor->parentWidget()) {
		if (cursor->property("sparkDockedSidebar").toBool()) {
			break;
		}
		if (cursor->property("sparkModalLayer").toBool()
			|| dynamic_cast<const ::Ui::LayerStackWidget*>(cursor) != nullptr
			|| dynamic_cast<const ::Ui::BoxContent*>(cursor) != nullptr
			|| dynamic_cast<const ::Ui::LayerWidget*>(cursor) != nullptr) {
			return false;
		}
	}

	const bool chatOnly = (WallpaperEngine::scope() == WallpaperScope::ChatOnly);
	if (chatOnly
		&& surface != ThemeSurfaceKind::Chat
		&& surface != ThemeSurfaceKind::Composer) {
		return false;
	}

	const auto dpr = topWin->devicePixelRatioF();
	const QWidget *refWidget = topWin;
	if (chatOnly) {
		// Anchor wallpaper to the chat column container so chat and composer align seamlessly.
		refWidget = widget;
		for (const QWidget *cur = widget; cur && cur != topWin; cur = cur->parentWidget()) {
			if (cur->width() >= widget->width()
				&& cur->width() < topWin->width() - 120
				&& cur->height() >= widget->height()) {
				refWidget = cur;
			}
		}
	}

	const auto refSize = refWidget->size();
	if (refSize.isEmpty()) {
		return false;
	}
	const auto pixmap = WallpaperEngine::acquireWindowPixmap(refSize, dpr);
	if (pixmap.isNull()) {
		return false;
	}

	const auto offset = (refWidget == widget)
		? QPoint(0, 0)
		: widget->mapTo(refWidget, QPoint(0, 0));
	const auto pixDpr = std::max(pixmap.devicePixelRatio(), 1.0);
	const auto srcRect = QRectF(
		(clip.x() + offset.x()) * pixDpr,
		(clip.y() + offset.y()) * pixDpr,
		clip.width() * pixDpr,
		clip.height() * pixDpr);

	p.drawPixmap(QRectF(clip), pixmap, srcRect);

	if (applySurfaceGlassTint) {
		const auto winOffset = widget->mapTo(topWin, QPoint(0, 0));
		const int opacityPercent = ResolveGlassOpacityForWidget(
			widget,
			topWin,
			winOffset,
			baseTintColor,
			surface);
		const int alpha = std::clamp(opacityPercent * 255 / 100, 0, 255);
		if (alpha > 0) {
			p.fillRect(
				clip,
				QColor(
					baseTintColor.red(),
					baseTintColor.green(),
					baseTintColor.blue(),
					alpha));
		}
	}
	return true;
#endif
}

#if defined(SPARK_DESKTOP_BUILD)

void SurfaceTheme::applyTelegramAccentColor(const QColor &color) {
	if (!color.isValid()) {
		return;
	}
	ensureInitialized();
	if (Core::IsAppLaunched()) {
		using namespace Window::Theme;
		const auto &object = Background()->themeObject();
		if (!object.cloud.id && !Background()->editingTheme()) {
			const auto schemes = EmbeddedThemes();
			const EmbeddedScheme *matched = nullptr;
			for (const auto &scheme : schemes) {
				if (object.pathAbsolute == scheme.path) {
					matched = &scheme;
					break;
				}
			}
			if (!matched && !schemes.empty()) {
				const auto wantNight = IsNightMode();
				for (const auto &scheme : schemes) {
					const bool isNight = (scheme.type != EmbeddedType::DayBlue)
						&& (scheme.type != EmbeddedType::Default);
					if (isNight == wantNight) {
						matched = &scheme;
						break;
					}
				}
			}
			if (matched) {
				auto &settings = Core::App().settings();
				bool changed = false;
				if (settings.systemAccentColorEnabled()) {
					settings.setSystemAccentColorEnabled(false);
					changed = true;
				}
				auto &colors = settings.themesAccentColors();
				if (colors.get(matched->type) != color) {
					colors.set(matched->type, color);
					changed = true;
				}
				if (changed) {
					Local::writeSettings();
				}
				ApplyDefaultWithPath(matched->path);
				KeepApplied();
			}
		}
	}
	// Also sync Spark AccentColor role when custom colors are active so both layers match.
	{
		auto &s = State();
		std::lock_guard lock(s.mutex);
		if (s.customColorsEnabled) {
			s.roleColors[RoleIndex(UiElementColorRole::AccentColor)] = ForceOpaque(color);
			const auto key = QString::fromUtf8(kKeyColorPrefix)
				+ QString::fromUtf8(RoleKeySuffix(UiElementColorRole::AccentColor));
			s.store.setValue(key, EncodeColor(ForceOpaque(color)));
			s.store.sync();
		}
	}
	applyPaletteOverrides(true);
	notifyChanged();
}

QColor SurfaceTheme::currentTelegramAccentColor() {
	if (Core::IsAppLaunched()) {
		using namespace Window::Theme;
		const auto &settings = Core::App().settings();
		if (settings.systemAccentColorEnabled()) {
			if (const auto sys = SystemAccentColor()) {
				return *sys;
			}
		}
		const auto &object = Background()->themeObject();
		for (const auto &scheme : EmbeddedThemes()) {
			if (object.pathAbsolute == scheme.path) {
				if (const auto custom = settings.themesAccentColors().get(scheme.type)) {
					return *custom;
				}
				return scheme.accentColor;
			}
		}
	}
	return resolvedRoleColor(UiElementColorRole::AccentColor);
}

bool SurfaceTheme::systemAccentColorSupported() {
	return Window::Theme::SystemAccentColor().has_value();
}

bool SurfaceTheme::systemAccentColorEnabled() {
	return Core::IsAppLaunched()
		&& Core::App().settings().systemAccentColorEnabled();
}

void SurfaceTheme::setSystemAccentColorEnabled(bool enabled) {
	if (!Core::IsAppLaunched()) {
		return;
	}
	auto &settings = Core::App().settings();
	if (settings.systemAccentColorEnabled() != enabled) {
		settings.setSystemAccentColorEnabled(enabled);
		Local::writeSettings();
	}
	using namespace Window::Theme;
	const auto &object = Background()->themeObject();
	for (const auto &scheme : EmbeddedThemes()) {
		if (object.pathAbsolute == scheme.path) {
			ApplyDefaultWithPath(scheme.path);
			KeepApplied();
			break;
		}
	}
	if (enabled) {
		if (const auto sys = SystemAccentColor()) {
			auto &s = State();
			std::lock_guard lock(s.mutex);
			if (s.customColorsEnabled) {
				s.roleColors[RoleIndex(UiElementColorRole::AccentColor)] = ForceOpaque(*sys);
				const auto key = QString::fromUtf8(kKeyColorPrefix)
					+ QString::fromUtf8(RoleKeySuffix(UiElementColorRole::AccentColor));
				s.store.setValue(key, EncodeColor(ForceOpaque(*sys)));
				s.store.sync();
			}
		}
	}
	applyPaletteOverrides(true);
	notifyChanged();
}

void SurfaceTheme::notifyChanged() {
	if (!IsMainGuiThread()) {
		crl::on_main([] {
			SurfaceTheme::notifyChanged();
		});
		return;
	}
	State().changes.fire({});
	UpdateAllWindows();
}

rpl::producer<> SurfaceTheme::changes() {
	ensureInitialized();
	return State().changes.events();
}

#endif // SPARK_DESKTOP_BUILD

} // namespace Spark
