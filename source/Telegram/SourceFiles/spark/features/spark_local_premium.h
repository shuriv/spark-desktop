// Spark Desktop - Full Local Telegram Premium Profile & Emoji Status Engine.
// Purely local customization persisted per AccountId; never claims server Premium quota.
#pragma once

#include "spark/spark_types.h"

#include <cstdint>
#include <optional>

class PeerData;
class UserData;

namespace Spark {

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

#if defined(SPARK_DESKTOP_BUILD)
	[[nodiscard]] static bool shouldShowVisualPremiumFor(
		const PeerData *peer) noexcept;
	static void applyToSelfUser(UserData *selfUser);
#endif // SPARK_DESKTOP_BUILD
};

} // namespace Spark
