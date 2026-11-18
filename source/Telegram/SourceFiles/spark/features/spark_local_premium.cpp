// Spark Desktop - Full Local Telegram Premium Profile & Emoji Status Engine.
// Purely local customization persisted per AccountId; never claims server Premium quota.
#include "spark/features/spark_local_premium.h"

#include "spark/features/spark_power_tools.h"
#include "spark/spark_settings.h"

#include <QtCore/QSettings>
#include <QtCore/QString>
#include <QtCore/QVariant>

#if defined(SPARK_DESKTOP_BUILD)
#include "data/data_changes.h"
#include "data/data_peer.h"
#include "data/data_user.h"
#include "main/main_session.h"
#endif // SPARK_DESKTOP_BUILD

#include <mutex>

namespace Spark {
namespace {

constexpr auto kSettingsGroup = "SparkDesktop";
constexpr auto kChangedKey = "LocalPremium.Changed";

[[nodiscard]] QString settingsFilePath() {
	if (!qEnvironmentVariable("SPARK_PROFILE_DIR").isEmpty()) {
		return SparkSettings::appDataDir() + QStringLiteral("/settings.ini");
	}
	return QSettings(
		QSettings::IniFormat,
		QSettings::UserScope,
		QStringLiteral("SparkDesktop"),
		QStringLiteral("Spark")).fileName();
}

struct SettingsStore {
	std::mutex mutex;
	QSettings store;

	SettingsStore()
	: store(settingsFilePath(), QSettings::IniFormat) {
		store.beginGroup(QString::fromUtf8(kSettingsGroup));
	}
};

SettingsStore &settingsStore() {
	static SettingsStore instance;
	return instance;
}

[[nodiscard]] QString keyFor(AccountId accountId, const QString &field) {
	return QStringLiteral("LocalPrem.%1.%2")
		.arg(static_cast<qint64>(accountId))
		.arg(field);
}

void publishChanged() {
	SparkSettings::publish(QString::fromUtf8(kChangedKey));
}

} // namespace

bool LocalPremium::isActiveForSelf() noexcept {
	return PowerTools::localPremiumBadge() && !SparkSettings::streamerMode();
}

LocalPremiumProfile LocalPremium::profile(AccountId accountId) {
	LocalPremiumProfile result;
	if (accountId == 0) {
		return result;
	}
	auto &s = settingsStore();
	const std::lock_guard<std::mutex> lock(s.mutex);
	result.emojiStatusDocId = static_cast<std::uint64_t>(
		s.store.value(keyFor(accountId, QStringLiteral("emojiStatusDocId")), 0)
			.toULongLong());
	result.hasNameColor = s.store.value(
		keyFor(accountId, QStringLiteral("hasNameColor")),
		false).toBool();
	result.nameColorIndex = static_cast<std::uint8_t>(
		s.store.value(keyFor(accountId, QStringLiteral("nameColorIndex")), 0)
			.toUInt());
	result.nameBgEmojiId = static_cast<std::uint64_t>(
		s.store.value(keyFor(accountId, QStringLiteral("nameBgEmojiId")), 0)
			.toULongLong());
	result.hasProfileColor = s.store.value(
		keyFor(accountId, QStringLiteral("hasProfileColor")),
		false).toBool();
	result.profileColorIndex = static_cast<std::uint8_t>(
		s.store.value(keyFor(accountId, QStringLiteral("profileColorIndex")), 0)
			.toUInt());
	result.profileBgEmojiId = static_cast<std::uint64_t>(
		s.store.value(keyFor(accountId, QStringLiteral("profileBgEmojiId")), 0)
			.toULongLong());
	return result;
}

void LocalPremium::setEmojiStatus(AccountId accountId, std::uint64_t docId) {
	if (accountId == 0) {
		return;
	}
	{
		auto &s = settingsStore();
		const std::lock_guard<std::mutex> lock(s.mutex);
		s.store.setValue(
			keyFor(accountId, QStringLiteral("emojiStatusDocId")),
			static_cast<qulonglong>(docId));
		s.store.sync();
	}
	publishChanged();
}

void LocalPremium::setNameAppearance(
		AccountId accountId,
		std::optional<std::uint8_t> colorIndex,
		std::uint64_t backgroundEmojiId) {
	if (accountId == 0) {
		return;
	}
	{
		auto &s = settingsStore();
		const std::lock_guard<std::mutex> lock(s.mutex);
		s.store.setValue(
			keyFor(accountId, QStringLiteral("hasNameColor")),
			colorIndex.has_value());
		s.store.setValue(
			keyFor(accountId, QStringLiteral("nameColorIndex")),
			static_cast<uint>(colorIndex.value_or(0)));
		s.store.setValue(
			keyFor(accountId, QStringLiteral("nameBgEmojiId")),
			static_cast<qulonglong>(backgroundEmojiId));
		s.store.sync();
	}
	publishChanged();
}

void LocalPremium::setProfileAppearance(
		AccountId accountId,
		std::optional<std::uint8_t> colorIndex,
		std::uint64_t backgroundEmojiId) {
	if (accountId == 0) {
		return;
	}
	{
		auto &s = settingsStore();
		const std::lock_guard<std::mutex> lock(s.mutex);
		s.store.setValue(
			keyFor(accountId, QStringLiteral("hasProfileColor")),
			colorIndex.has_value());
		s.store.setValue(
			keyFor(accountId, QStringLiteral("profileColorIndex")),
			static_cast<uint>(colorIndex.value_or(0)));
		s.store.setValue(
			keyFor(accountId, QStringLiteral("profileBgEmojiId")),
			static_cast<qulonglong>(backgroundEmojiId));
		s.store.sync();
	}
	publishChanged();
}

void LocalPremium::clearAll(AccountId accountId) {
	if (accountId == 0) {
		return;
	}
	{
		auto &s = settingsStore();
		const std::lock_guard<std::mutex> lock(s.mutex);
		s.store.remove(keyFor(accountId, QStringLiteral("emojiStatusDocId")));
		s.store.remove(keyFor(accountId, QStringLiteral("hasNameColor")));
		s.store.remove(keyFor(accountId, QStringLiteral("nameColorIndex")));
		s.store.remove(keyFor(accountId, QStringLiteral("nameBgEmojiId")));
		s.store.remove(keyFor(accountId, QStringLiteral("hasProfileColor")));
		s.store.remove(keyFor(accountId, QStringLiteral("profileColorIndex")));
		s.store.remove(keyFor(accountId, QStringLiteral("profileBgEmojiId")));
		s.store.sync();
	}
	publishChanged();
}

#if defined(SPARK_DESKTOP_BUILD)

bool LocalPremium::shouldShowVisualPremiumFor(const PeerData *peer) noexcept {
	return peer && (peer->isPremium() || (peer->isSelf() && isActiveForSelf()));
}

void LocalPremium::applyToSelfUser(UserData *selfUser) {
	if (!selfUser || selfUser->isPremium() || !isActiveForSelf()) {
		return;
	}
	const auto accountId = static_cast<AccountId>(
		selfUser->session().userId().bare);
	if (accountId == 0) {
		return;
	}
	const auto p = profile(accountId);
	if (p.emojiStatusDocId != 0) {
		selfUser->setEmojiStatus(EmojiStatusId{
			.documentId = DocumentId(p.emojiStatusDocId),
		});
	}
	if (p.hasNameColor || p.nameBgEmojiId != 0) {
		auto changed = false;
		if (p.hasNameColor) {
			changed |= selfUser->changeColorIndex(p.nameColorIndex);
		} else {
			changed |= selfUser->clearColorIndex();
		}
		changed |= selfUser->changeBackgroundEmojiId(
			DocumentId(p.nameBgEmojiId));
		if (changed) {
			selfUser->session().changes().peerUpdated(
				selfUser,
				Data::PeerUpdate::Flag::Color
					| Data::PeerUpdate::Flag::BackgroundEmoji);
		}
	}
	if (p.hasProfileColor || p.profileBgEmojiId != 0) {
		auto changed = false;
		if (p.hasProfileColor) {
			changed |= selfUser->changeColorProfileIndex(p.profileColorIndex);
		} else {
			changed |= selfUser->clearColorProfileIndex();
		}
		changed |= selfUser->changeProfileBackgroundEmojiId(
			DocumentId(p.profileBgEmojiId));
		if (changed) {
			selfUser->session().changes().peerUpdated(
				selfUser,
				Data::PeerUpdate::Flag::ColorProfile
					| Data::PeerUpdate::Flag::BackgroundEmoji);
		}
	}
}

#endif // SPARK_DESKTOP_BUILD

} // namespace Spark
