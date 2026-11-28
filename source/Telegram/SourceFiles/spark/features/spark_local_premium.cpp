// Spark Desktop - Full Local Telegram Premium Profile & Emoji Status Engine.
// Purely local customization persisted per AccountId; never claims server Premium quota.
#include "spark/features/spark_local_premium.h"

#include "spark/features/spark_power_tools.h"
#include "spark/spark_i18n.h"
#include "spark/spark_settings.h"
#include "spark/theme/spark_wallpaper_engine.h"

#include <QtCore/QDateTime>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QSettings>
#include <QtCore/QString>
#include <QtCore/QVariant>
#include <QtGui/QLinearGradient>
#include <QtGui/QPainter>
#include <QtGui/QPainterPath>

#include <rpl/event_stream.h>

#if defined(SPARK_DESKTOP_BUILD)
#include "core/application.h"
#include "data/data_changes.h"
#include "data/data_peer.h"
#include "data/data_user.h"
#include "main/main_session.h"
#include "tray.h"
#include "window/main_window.h"
#include "window/window_controller.h"

#include <crl/crl_async.h>
#include <crl/crl_on_main.h>
#endif // SPARK_DESKTOP_BUILD

#if defined(Q_OS_WIN)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#ifdef small
#undef small
#endif
#endif // Q_OS_WIN

#include <algorithm>
#include <atomic>
#include <mutex>
#include <unordered_map>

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
	bool loadedExtras = false;
	std::unordered_map<PeerKey, LocalChatWallpaper> chatWallpapers;
	AppIconPreset iconPreset = AppIconPreset::Default;
	QImage cachedIconImage;
	bool autoStatusEnabled = false;
	QString detectedActivity;
	rpl::event_stream<PeerId> chatWallpaperChanges;

	SettingsStore()
	: store(settingsFilePath(), QSettings::IniFormat) {
		store.beginGroup(QString::fromUtf8(kSettingsGroup));
	}
};

std::atomic<std::uint64_t> gAppIconRevision{ 1 };
std::atomic<qint64> gLastActivityPollMs{ 0 };
std::atomic<bool> gActivityPollInFlight{ false };

SettingsStore &settingsStore() {
	static SettingsStore instance;
	return instance;
}

[[nodiscard]] QImage renderPresetIcon(AppIconPreset preset) {
	if (preset == AppIconPreset::Default) {
		return {};
	}
	constexpr int kSize = 256;
	QImage img(kSize, kSize, QImage::Format_ARGB32_Premultiplied);
	img.fill(Qt::transparent);
	QPainter p(&img);
	p.setRenderHint(QPainter::Antialiasing, true);

	QColor bg1(0x1D, 0x4E, 0xD8), bg2(0x0E, 0xA5, 0xE9);
	QColor star1(0xFF, 0xFF, 0xFF), star2(0xE0, 0xF2, 0xFE);
	switch (preset) {
	case AppIconPreset::ClassicSpark:
		bg1 = QColor(0x25, 0x63, 0xEB);
		bg2 = QColor(0x38, 0xBD, 0xF8);
		break;
	case AppIconPreset::CyberNeon:
		bg1 = QColor(0x13, 0x0B, 0x2E);
		bg2 = QColor(0x4C, 0x1D, 0x95);
		star1 = QColor(0x00, 0xF5, 0xD4);
		star2 = QColor(0xFF, 0x2E, 0x97);
		break;
	case AppIconPreset::GoldPrestige:
		bg1 = QColor(0x1C, 0x19, 0x17);
		bg2 = QColor(0x44, 0x40, 0x3C);
		star1 = QColor(0xFD, 0xE0, 0x47);
		star2 = QColor(0xF5, 0x9E, 0x0B);
		break;
	case AppIconPreset::Obsidian:
		bg1 = QColor(0x09, 0x09, 0x0B);
		bg2 = QColor(0x18, 0x18, 0x1B);
		star1 = QColor(0x38, 0xBD, 0xF8);
		star2 = QColor(0x63, 0x66, 0xF1);
		break;
	case AppIconPreset::StealthGray:
		bg1 = QColor(0x33, 0x41, 0x55);
		bg2 = QColor(0x1E, 0x29, 0x3B);
		star1 = QColor(0xCB, 0xD5, 0xE1);
		star2 = QColor(0x94, 0xA3, 0xB8);
		break;
	default:
		return {};
	}

	QLinearGradient bgGrad(16, 16, kSize - 16, kSize - 16);
	bgGrad.setColorAt(0.0, bg1);
	bgGrad.setColorAt(1.0, bg2);
	p.setPen(Qt::NoPen);
	p.setBrush(bgGrad);
	p.drawRoundedRect(QRectF(12, 12, kSize - 24, kSize - 24), 56, 56);

	const auto makeStar = [](QPointF c, qreal r, qreal waist) {
		const qreal w = r * waist;
		QPainterPath path;
		path.moveTo(c.x(), c.y() - r);
		path.quadTo(c.x() + w, c.y() - w, c.x() + r, c.y());
		path.quadTo(c.x() + w, c.y() + w, c.x(), c.y() + r);
		path.quadTo(c.x() - w, c.y() + w, c.x() - r, c.y());
		path.quadTo(c.x() - w, c.y() - w, c.x(), c.y() - r);
		path.closeSubpath();
		return path;
	};
	QLinearGradient starGrad(48, 48, kSize - 48, kSize - 48);
	starGrad.setColorAt(0.0, star1);
	starGrad.setColorAt(1.0, star2);
	p.fillPath(makeStar(QPointF(118, 138), 86, 0.14), starGrad);
	p.fillPath(makeStar(QPointF(192, 68), 34, 0.12), starGrad);
	return img;
}

void ensureExtrasLoadedLocked(SettingsStore &s) {
	if (s.loadedExtras) {
		return;
	}
	s.loadedExtras = true;
	const int rawPreset = std::clamp(
		s.store.value(QStringLiteral("LocalPrem.AppIconPreset"), 0).toInt(),
		static_cast<int>(AppIconPreset::Default),
		static_cast<int>(AppIconPreset::StealthGray));
	// Migrate retired cringe icon presets (CyberNeon=2, GoldPrestige=3) to Default
	// while preserving Obsidian=4 and StealthGray=5 integer ordinals.
	if (rawPreset == static_cast<int>(AppIconPreset::CyberNeon)
		|| rawPreset == static_cast<int>(AppIconPreset::GoldPrestige)) {
		s.iconPreset = AppIconPreset::Default;
		s.store.setValue(
			QStringLiteral("LocalPrem.AppIconPreset"),
			static_cast<int>(AppIconPreset::Default));
		s.store.sync();
	} else {
		s.iconPreset = static_cast<AppIconPreset>(rawPreset);
	}
	s.cachedIconImage = renderPresetIcon(s.iconPreset);
	s.autoStatusEnabled = s.store.value(
		QStringLiteral("LocalPrem.AutoStatusByApp"),
		false).toBool();

	const auto rawWp = s.store.value(
		QStringLiteral("LocalPrem.ChatWallpapersJson")).toString();
	if (!rawWp.trimmed().isEmpty()) {
		const auto doc = QJsonDocument::fromJson(rawWp.toUtf8());
		if (doc.isArray()) {
			for (const auto &v : doc.array()) {
				if (!v.isObject()) {
					continue;
				}
				const auto o = v.toObject();
				const auto acct = static_cast<AccountId>(
					o.value(QStringLiteral("accountId")).toInteger(0));
				const auto peer = static_cast<PeerId>(
					o.value(QStringLiteral("peerId")).toInteger(0));
				LocalChatWallpaper wp;
				wp.path = o.value(QStringLiteral("path")).toString().trimmed();
				wp.dimPercent = std::clamp(
					o.value(QStringLiteral("dimPercent")).toInt(25), 0, 90);
				wp.blurred = o.value(QStringLiteral("blurred")).toBool(false);
				if (acct != 0 && peer != 0 && wp.active()) {
					s.chatWallpapers[PeerKey{ acct, peer }] = std::move(wp);
				}
			}
		}
	}
}

void saveChatWallpapersLocked(SettingsStore &s) {
	QJsonArray arr;
	for (const auto &[key, wp] : s.chatWallpapers) {
		if (!wp.active()) {
			continue;
		}
		QJsonObject o;
		o.insert(QStringLiteral("accountId"), static_cast<qint64>(key.accountId));
		o.insert(QStringLiteral("peerId"), static_cast<qint64>(key.peerId));
		o.insert(QStringLiteral("path"), wp.path);
		o.insert(QStringLiteral("dimPercent"), wp.dimPercent);
		o.insert(QStringLiteral("blurred"), wp.blurred);
		arr.append(o);
	}
	s.store.setValue(
		QStringLiteral("LocalPrem.ChatWallpapersJson"),
		QString::fromUtf8(QJsonDocument(arr).toJson(QJsonDocument::Compact)));
	s.store.sync();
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

LocalChatWallpaper LocalPremium::chatWallpaper(
		AccountId accountId,
		PeerId peerId) {
	if (accountId == 0 || peerId == 0) {
		return {};
	}
	auto &s = settingsStore();
	const std::lock_guard<std::mutex> lock(s.mutex);
	ensureExtrasLoadedLocked(s);
	const auto it = s.chatWallpapers.find(PeerKey{ accountId, peerId });
	return (it != s.chatWallpapers.end()) ? it->second : LocalChatWallpaper{};
}

void LocalPremium::setChatWallpaper(
		AccountId accountId,
		PeerId peerId,
		const LocalChatWallpaper &wallpaper) {
	if (accountId == 0 || peerId == 0) {
		return;
	}
	if (!wallpaper.active()) {
		clearChatWallpaper(accountId, peerId);
		return;
	}
	const auto candidatePath = wallpaper.path.trimmed();
	const auto check = WallpaperEngine::validateCandidate(candidatePath);
	if (!check.ok) {
		return;
	}
	WallpaperEngine::armExternalWallpaperSentinel(candidatePath);
	{
		auto &s = settingsStore();
		const std::lock_guard<std::mutex> lock(s.mutex);
		ensureExtrasLoadedLocked(s);
		LocalChatWallpaper clean = wallpaper;
		clean.path = candidatePath;
		clean.dimPercent = std::clamp(clean.dimPercent, 0, 90);
		s.chatWallpapers[PeerKey{ accountId, peerId }] = std::move(clean);
		saveChatWallpapersLocked(s);
	}
	WallpaperEngine::disarmExternalWallpaperSentinel();
	SparkSettings::publish(QStringLiteral("LocalPremium.ChatWallpaper"));
	publishChanged();
#if defined(SPARK_DESKTOP_BUILD)
	crl::on_main([peerId] {
		settingsStore().chatWallpaperChanges.fire_copy(peerId);
	});
#endif
}

void LocalPremium::clearChatWallpaper(AccountId accountId, PeerId peerId) {
	if (accountId == 0 || peerId == 0) {
		return;
	}
	bool removed = false;
	{
		auto &s = settingsStore();
		const std::lock_guard<std::mutex> lock(s.mutex);
		ensureExtrasLoadedLocked(s);
		removed = (s.chatWallpapers.erase(PeerKey{ accountId, peerId }) > 0);
		if (removed) {
			saveChatWallpapersLocked(s);
		}
	}
	if (removed) {
		SparkSettings::publish(QStringLiteral("LocalPremium.ChatWallpaper"));
		publishChanged();
#if defined(SPARK_DESKTOP_BUILD)
		crl::on_main([peerId] {
			settingsStore().chatWallpaperChanges.fire_copy(peerId);
		});
#endif
	}
}

rpl::producer<PeerId> LocalPremium::chatWallpaperChanged() {
	return settingsStore().chatWallpaperChanges.events();
}

AppIconPreset LocalPremium::appIconPreset() {
	auto &s = settingsStore();
	const std::lock_guard<std::mutex> lock(s.mutex);
	ensureExtrasLoadedLocked(s);
	return s.iconPreset;
}

void LocalPremium::setAppIconPreset(AppIconPreset preset) {
	{
		auto &s = settingsStore();
		const std::lock_guard<std::mutex> lock(s.mutex);
		ensureExtrasLoadedLocked(s);
		s.iconPreset = preset;
		s.cachedIconImage = renderPresetIcon(preset);
		s.store.setValue(
			QStringLiteral("LocalPrem.AppIconPreset"),
			static_cast<int>(preset));
		s.store.sync();
	}
	gAppIconRevision.fetch_add(1, std::memory_order_acq_rel);
	SparkSettings::publish(QStringLiteral("LocalPremium.AppIcon"));
	publishChanged();
#if defined(SPARK_DESKTOP_BUILD)
	refreshApplicationIconsNow();
#endif
}

QImage LocalPremium::customAppIconImage() {
	auto &s = settingsStore();
	const std::lock_guard<std::mutex> lock(s.mutex);
	ensureExtrasLoadedLocked(s);
	return s.cachedIconImage;
}

std::uint64_t LocalPremium::customAppIconRevision() noexcept {
	return gAppIconRevision.load(std::memory_order_acquire);
}

bool LocalPremium::autoStatusByAppEnabled() {
	auto &s = settingsStore();
	const std::lock_guard<std::mutex> lock(s.mutex);
	ensureExtrasLoadedLocked(s);
	return s.autoStatusEnabled;
}

void LocalPremium::setAutoStatusByAppEnabled(bool enabled) {
	{
		auto &s = settingsStore();
		const std::lock_guard<std::mutex> lock(s.mutex);
		ensureExtrasLoadedLocked(s);
		s.autoStatusEnabled = enabled;
		s.store.setValue(QStringLiteral("LocalPrem.AutoStatusByApp"), enabled);
		s.store.sync();
	}
	SparkSettings::publish(QStringLiteral("LocalPremium.AutoStatus"));
	publishChanged();
	if (enabled) {
		pollForegroundActivityAsync();
	}
}

QString LocalPremium::detectedActivityStatus() {
	auto &s = settingsStore();
	const std::lock_guard<std::mutex> lock(s.mutex);
	ensureExtrasLoadedLocked(s);
	return s.detectedActivity;
}

void LocalPremium::pollForegroundActivityAsync() {
#if defined(SPARK_DESKTOP_BUILD) && defined(Q_OS_WIN)
	if (!autoStatusByAppEnabled() || SparkSettings::streamerMode()) {
		return;
	}
	const qint64 now = QDateTime::currentMSecsSinceEpoch();
	const qint64 prev = gLastActivityPollMs.load(std::memory_order_acquire);
	if (now - prev < 4000) {
		return;
	}
	if (gActivityPollInFlight.exchange(true, std::memory_order_acq_rel)) {
		return;
	}
	gLastActivityPollMs.store(now, std::memory_order_release);
	crl::async([] {
		QString activity;
		if (const HWND fg = GetForegroundWindow()) {
			DWORD pid = 0;
			GetWindowThreadProcessId(fg, &pid);
			if (pid != 0) {
				if (const HANDLE h = OpenProcess(
						PROCESS_QUERY_LIMITED_INFORMATION,
						FALSE,
						pid)) {
					wchar_t buf[MAX_PATH * 2]{};
					DWORD len = MAX_PATH * 2;
					if (QueryFullProcessImageNameW(h, 0, buf, &len) && len > 0) {
						const auto exe = QFileInfo(
							QString::fromWCharArray(buf, int(len)))
							.fileName()
							.toLower();
						if (exe == u"code.exe"_q
							|| exe == u"devenv.exe"_q
							|| exe == u"clion64.exe"_q
							|| exe == u"idea64.exe"_q
							|| exe == u"pycharm64.exe"_q
							|| exe == u"cursor.exe"_q
							|| exe == u"windsurf.exe"_q) {
							activity = Spark::Tr("💻 Coding", "💻 Кодит", "💻 Programmiert");
						} else if (exe == u"obs64.exe"_q
							|| exe == u"obs32.exe"_q
							|| exe.contains(u"streamlabs"_q)) {
							activity = Spark::Tr("🎥 Streaming", "🎥 Стримит", "🎥 Streamt");
						} else if (exe == u"spotify.exe"_q
							|| exe == u"foobar2000.exe"_q
							|| exe == u"aimp.exe"_q) {
							activity = Spark::Tr("🎵 Listening", "🎵 Слушает музыку", "🎵 Hört Musik");
						} else if (exe == u"cs2.exe"_q
							|| exe == u"dota2.exe"_q
							|| exe == u"valorant.exe"_q
							|| exe == u"eldenring.exe"_q
							|| exe == u"cyberpunk2077.exe"_q
							|| exe == u"steam.exe"_q) {
							activity = Spark::Tr("🎮 Gaming", "🎮 Играет", "🎮 Spielt");
						}
					}
					CloseHandle(h);
				}
			}
		}
		bool changed = false;
		{
			auto &s = settingsStore();
			const std::lock_guard<std::mutex> lock(s.mutex);
			if (s.detectedActivity != activity) {
				s.detectedActivity = activity;
				changed = true;
			}
		}
		gActivityPollInFlight.store(false, std::memory_order_release);
		if (changed) {
			SparkSettings::publish(QStringLiteral("LocalPremium.AutoStatus"));
		}
	});
#endif
}

#if defined(SPARK_DESKTOP_BUILD)

void LocalPremium::refreshApplicationIconsNow() {
	crl::on_main([] {
		if (!Core::IsAppLaunched() || Core::Quitting()) {
			return;
		}
		Core::App().refreshApplicationIcon();
		Core::App().enumerateWindows([](not_null<Window::Controller*> window) {
			window->widget()->updateWindowIcon();
		});
		Core::App().tray().updateIconCounters();
	});
}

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
