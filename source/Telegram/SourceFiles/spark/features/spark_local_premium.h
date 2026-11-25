// Spark Desktop - Full Local Telegram Premium Profile & Emoji Status Engine.
// Purely local customization persisted per AccountId; never claims server Premium quota.
#pragma once

#include "spark/spark_types.h"

#include <QtCore/QString>
#include <QtGui/QImage>
#include <rpl/producer.h>

#include <cstdint>
#include <optional>

class PeerData;
class UserData;

namespace Spark {

enum class AppIconPreset : int {
	Default = 0,
	ClassicSpark = 1,
	CyberNeon = 2,
	GoldPrestige = 3,
	Obsidian = 4,
	StealthGray = 5,
};

struct LocalChatWallpaper {
	QString path;
	int dimPercent = 25;
	bool blurred = false;

	[[nodiscard]] bool active() const {
		return !path.trimmed().isEmpty();
	}
};

struct LocalPremiumProfile {
	std::uint64_t emojiStatusDocId = 0;
	bool hasNameColor = false;
	std::uint8_t nameColorIndex = 0;
	std::uint64_t nameBgEmojiId = 0;
	bool hasProfileColor = false;
	std::uint8_t profileColorIndex = 0;
	std::uint64_t profileBgEmojiId = 0;
};

class LocalPremium final {
public:
	[[nodiscard]] static bool isActiveForSelf() noexcept;

	[[nodiscard]] static LocalPremiumProfile profile(AccountId accountId);

	static void setEmojiStatus(AccountId accountId, std::uint64_t docId);
	static void setNameAppearance(
		AccountId accountId,
		std::optional<std::uint8_t> colorIndex,
		std::uint64_t backgroundEmojiId);
	static void setProfileAppearance(
		AccountId accountId,
		std::optional<std::uint8_t> colorIndex,
		std::uint64_t backgroundEmojiId);
	static void clearAll(AccountId accountId);

	// ---- Local Per-Chat Custom Wallpapers ----------------------------------
	[[nodiscard]] static LocalChatWallpaper chatWallpaper(
		AccountId accountId,
		PeerId peerId);
	static void setChatWallpaper(
		AccountId accountId,
		PeerId peerId,
		const LocalChatWallpaper &wallpaper);
	static void clearChatWallpaper(AccountId accountId, PeerId peerId);
	[[nodiscard]] static rpl::producer<PeerId> chatWallpaperChanged();

	// ---- Custom Application / Taskbar / Tray Icon Switcher -----------------
	[[nodiscard]] static AppIconPreset appIconPreset();
	static void setAppIconPreset(AppIconPreset preset);
	[[nodiscard]] static QImage customAppIconImage();
	[[nodiscard]] static std::uint64_t customAppIconRevision() noexcept;

	// ---- Auto-Status by Active Windows Process -----------------------------
	[[nodiscard]] static bool autoStatusByAppEnabled();
	static void setAutoStatusByAppEnabled(bool enabled);
	[[nodiscard]] static QString detectedActivityStatus();
	static void pollForegroundActivityAsync();

#if defined(SPARK_DESKTOP_BUILD)
	[[nodiscard]] static bool shouldShowVisualPremiumFor(
		const PeerData *peer) noexcept;
	static void applyToSelfUser(UserData *selfUser);
	static void refreshApplicationIconsNow();
#endif // SPARK_DESKTOP_BUILD
};

} // namespace Spark
