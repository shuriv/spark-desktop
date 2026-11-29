#include "spark/features/spark_nextgen.h"

#include "spark/spark_i18n.h"
#include "spark/spark_settings.h"

#include <sqlite3.h>

#include <QtCore/QByteArray>
#include <QtCore/QCoreApplication>
#include <QtCore/QDate>
#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QHash>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QMap>
#include <QtCore/QRandomGenerator>
#include <QtCore/QRegularExpression>
#include <QtCore/QSettings>
#include <QtCore/QThread>
#include <QtCore/QTime>
#include <QtCore/QUrl>
#include <QtCore/QVariant>
#include <QtGui/QClipboard>
#include <QtGui/QGuiApplication>

#if defined(SPARK_DESKTOP_BUILD)
#include "core/application.h"
#include "data/data_peer.h"
#include "data/data_session.h"
#include "dialogs/dialogs_main_list.h"
#include "main/main_account.h"
#include "main/main_domain.h"
#include "main/main_session.h"
#include "window/window_controller.h"
#include "window/window_session_controller.h"

#include <QtNetwork/QHostAddress>
#include <QtNetwork/QLocalServer>
#include <QtNetwork/QLocalSocket>
#include <QtWidgets/QWidget>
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
#include <tlhelp32.h>
#ifdef small
#undef small
#endif
#ifdef min
#undef min
#endif
#ifdef max
#undef max
#endif
#endif // Q_OS_WIN

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace Spark::NextGen {
namespace {

constexpr auto kSettingsGroup = "SparkDesktop";
constexpr auto kEventChanged = "NextGen.Changed";
constexpr auto kEventStickyBarChanged = "NextGen.StickyBarChanged";
constexpr auto kEventIpcChanged = "NextGen.IpcChanged";

constexpr auto kEventAutoTrimVoice = "NextGen.AutoTrimVoice";
constexpr auto kEventVoicePitch = "NextGen.VoicePitch";
constexpr auto kEventPunto = "NextGen.Punto";
constexpr auto kEventSnippets = "NextGen.Snippets";
constexpr auto kEventSelectiveBlur = "NextGen.SelectiveBlur";
constexpr auto kEventAutoDetectStream = "NextGen.AutoDetectStream";
constexpr auto kEventLinkXray = "NextGen.LinkXray";
constexpr auto kEventStripMetadata = "NextGen.StripMetadata";
constexpr auto kEventPeerIdentityLog = "NextGen.PeerIdentityLog";
constexpr auto kEventStickyBar = "NextGen.StickyBar";
constexpr auto kEventPersonaShield = "NextGen.PersonaShield";
constexpr auto kEventConfirmPublicGroup = "NextGen.ConfirmPublicGroup";
constexpr auto kEventLocalIpc = "NextGen.LocalIpc";
constexpr auto kEventQuickHud = "NextGen.QuickHud";
constexpr auto kEventDrawerQuickToggles = "NextGen.DrawerQuickToggles";
constexpr auto kEventFullSidebarMode = "NextGen.FullSidebarMode";
constexpr auto kEventPeerMenuPins = "NextGen.PeerMenuPins";
constexpr auto kEventStreamerWhitelist = "NextGen.StreamerWhitelist";
constexpr auto kEventStreamerBlurChatMedia = "NextGen.StreamerBlurChatMedia";
constexpr auto kEventSnoozeHideInList = "NextGen.SnoozeHideInList";
constexpr auto kEventCustomHotkeys = "NextGen.CustomHotkeys";

constexpr auto kKeySnoozesJson = "NextGen.SnoozesJson";
constexpr auto kKeySnippetsJson = "NextGen.SnippetsJson";
constexpr auto kKeySnippetsSeeded = "NextGen.SnippetsSeeded";
constexpr auto kKeyCrmTagsJson = "NextGen.CrmTagsJson";
constexpr auto kKeyStreamerWhitelistJson = "NextGen.StreamerWhitelistJson";
constexpr auto kKeyPeerMenuPins = "NextGen.PeerMenuPins";
constexpr auto kKeyPeerMenuPinsConfigured = "NextGen.PeerMenuPinsConfigured";
constexpr auto kKeyCustomHotkeysJson = "NextGen.CustomHotkeysJson";

constexpr auto kKeyPuntoShortcut = "NextGen.PuntoShortcutEnabled";
constexpr auto kKeyTextSnippets = "NextGen.TextSnippetsEnabled";
constexpr auto kKeyAutoTrimVoice = "NextGen.AutoTrimVoiceSilence";
constexpr auto kKeyVoicePitch = "NextGen.VoicePitchSemitones";
constexpr auto kKeySelectiveBlur = "NextGen.SelectiveStreamerBlur";
constexpr auto kKeyAutoDetectStream = "NextGen.AutoDetectStreamingApps";
constexpr auto kKeyLinkXray = "NextGen.LinkXrayEnabled";
constexpr auto kKeyStripMetadata = "NextGen.StripOutgoingMetadata";
constexpr auto kKeyPeerIdentityLog = "NextGen.PeerIdentityLogEnabled";
constexpr auto kKeyStickyBarInChat = "NextGen.ShowStickyNoteBarInChat";
constexpr auto kKeyPersonaShield = "NextGen.PersonaShieldEnabled";
constexpr auto kKeyConfirmPublicGroup = "NextGen.ConfirmPublicGroupSend";
constexpr auto kKeyLocalIpcEnabled = "NextGen.LocalIpcEnabled";
constexpr auto kKeyQuickHud = "NextGen.ShowQuickHudStrip";
constexpr auto kKeyDrawerQuickToggles = "NextGen.ShowDrawerQuickToggles";
constexpr auto kKeyFullSidebarMode = "NextGen.FullSidebarMode";
constexpr auto kKeySnoozeHideInList = "NextGen.HideSnoozedInChatList";
constexpr auto kKeyStreamerBlurChatMedia = "NextGen.StreamerBlurChatMedia";

constexpr qint64 kProcessPollThrottleMs = 3000;
constexpr int kMaxIdentityRows = 5000;
constexpr qsizetype kMaxIpcLineBytes = 64 * 1024;

std::atomic<bool> gInitialized{ false };
std::atomic<bool> gHasAnySnoozes{ false };
std::atomic<bool> gHasAnyStreamerWhitelist{ false };
std::atomic<bool> gPuntoShortcutEnabled{ true };
std::atomic<bool> gTextSnippetsEnabled{ true };
std::atomic<bool> gAutoTrimVoiceSilence{ false };
std::atomic<int> gVoicePitchSemitones{ 0 };
std::atomic<bool> gSelectiveStreamerBlur{ false };
std::atomic<bool> gAutoDetectStreamingApps{ false };
std::atomic<bool> gStreamingDetected{ false };
std::atomic<bool> gStreamerBlurChatMedia{ false };
std::atomic<bool> gLinkXrayEnabled{ true };
std::atomic<bool> gStripOutgoingMetadata{ true };
std::atomic<bool> gPeerIdentityLogEnabled{ true };
std::atomic<bool> gShowStickyNoteBarInChat{ true };
std::atomic<bool> gPersonaShieldEnabled{ false };
std::atomic<bool> gConfirmPublicGroupSend{ false };
std::atomic<bool> gLocalIpcEnabled{ false };
std::atomic<bool> gShowQuickHudStrip{ true };
std::atomic<bool> gShowDrawerQuickToggles{ true };
std::atomic<bool> gFullSidebarMode{ false };
std::atomic<bool> gHideSnoozedInChatList{ true };

std::atomic<qint64> gLastProcessPollMs{ 0 };
std::atomic<bool> gProcessPollInFlight{ false };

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

[[nodiscard]] bool isMainGuiThread() {
	const auto *app = QCoreApplication::instance();
	return app && (QThread::currentThread() == app->thread());
}

void publishEvent(const char *key) {
	SparkSettings::publish(QString::fromUtf8(key));
}

#if defined(SPARK_DESKTOP_BUILD)
void updateAllWindowsOnMain() {
	auto trigger = [] {
		if (!Core::IsAppLaunched() || Core::Quitting()) {
			return;
		}
		Core::App().enumerateWindows([](not_null<Window::Controller*> window) {
			const auto widget = window->widget();
			if (const auto body = widget->bodyWidget()) {
				body->update();
			}
			widget->update();
		});
	};
	if (isMainGuiThread()) {
		trigger();
	} else {
		crl::on_main(std::move(trigger));
	}
}
#endif // SPARK_DESKTOP_BUILD

struct NextGenState final {
	std::mutex mutex;
	QSettings store;
	QVector<SnoozedChatEntry> snoozes;
	QVector<TextSnippet> snippets;
	std::unordered_map<PeerKey, PeerCrmTagInfo> crmTags;
	std::unordered_set<PeerKey> streamerWhitelist;
	QStringList pinnedPeerMenuActions;
	QMap<QString, QString> customHotkeys;
	QString diffCodeSnippet;
	QString diffCodeLabel;

	NextGenState()
	: store(settingsFilePath(), QSettings::IniFormat) {
		store.beginGroup(QString::fromUtf8(kSettingsGroup));
	}
};

NextGenState &state() {
	static NextGenState instance;
	return instance;
}

void loadSnoozesLocked(NextGenState &s) {
	s.snoozes.clear();
	const auto raw = s.store.value(
		QString::fromUtf8(kKeySnoozesJson)).toString();
	if (!raw.trimmed().isEmpty()) {
		const auto doc = QJsonDocument::fromJson(raw.toUtf8());
		if (doc.isArray()) {
			const auto arr = doc.array();
			s.snoozes.reserve(arr.size());
			for (const auto &val : arr) {
				if (!val.isObject()) {
					continue;
				}
				const auto obj = val.toObject();
				SnoozedChatEntry entry;
				entry.accountId = static_cast<AccountId>(
					obj.value(QStringLiteral("accountId")).toInteger(0));
				entry.peerId = static_cast<PeerId>(
					obj.value(QStringLiteral("peerId")).toInteger(0));
				entry.wakeAtUnixMs = static_cast<qint64>(
					obj.value(QStringLiteral("wakeAtUnixMs")).toInteger(0));
				entry.peerTitle = obj.value(QStringLiteral("peerTitle")).toString();
				if (entry.accountId != 0
					&& entry.peerId != 0
					&& entry.wakeAtUnixMs > 0) {
					s.snoozes.push_back(std::move(entry));
				}
			}
		}
	}
	std::sort(
		s.snoozes.begin(),
		s.snoozes.end(),
		[](const SnoozedChatEntry &a, const SnoozedChatEntry &b) {
			return a.wakeAtUnixMs < b.wakeAtUnixMs;
		});
	gHasAnySnoozes.store(!s.snoozes.isEmpty(), std::memory_order_release);
}

void saveSnoozesLocked(NextGenState &s) {
	QJsonArray arr;
	for (const auto &entry : s.snoozes) {
		QJsonObject obj;
		obj.insert(
			QStringLiteral("accountId"),
			static_cast<qint64>(entry.accountId));
		obj.insert(
			QStringLiteral("peerId"),
			static_cast<qint64>(entry.peerId));
		obj.insert(QStringLiteral("wakeAtUnixMs"), entry.wakeAtUnixMs);
		obj.insert(QStringLiteral("peerTitle"), entry.peerTitle);
		arr.append(obj);
	}
	s.store.setValue(
		QString::fromUtf8(kKeySnoozesJson),
		QString::fromUtf8(QJsonDocument(arr).toJson(QJsonDocument::Compact)));
	s.store.sync();
	gHasAnySnoozes.store(!s.snoozes.isEmpty(), std::memory_order_release);
}

[[nodiscard]] QString normalizeTrigger(const QString &trigger) {
	auto t = trigger.trimmed().toLower();
	if (!t.isEmpty() && !t.startsWith(QChar(';'))) {
		t.prepend(QChar(';'));
	}
	return t;
}

void saveSnippetsLocked(NextGenState &s) {
	QJsonArray arr;
	for (const auto &sn : s.snippets) {
		QJsonObject obj;
		obj.insert(QStringLiteral("trigger"), sn.trigger);
		obj.insert(QStringLiteral("body"), sn.body);
		arr.append(obj);
	}
	s.store.setValue(
		QString::fromUtf8(kKeySnippetsJson),
		QString::fromUtf8(QJsonDocument(arr).toJson(QJsonDocument::Compact)));
	s.store.setValue(QString::fromUtf8(kKeySnippetsSeeded), true);
	s.store.sync();
}

void loadSnippetsLocked(NextGenState &s) {
	s.snippets.clear();
	const auto raw = s.store.value(
		QString::fromUtf8(kKeySnippetsJson)).toString();
	if (!raw.trimmed().isEmpty()) {
		const auto doc = QJsonDocument::fromJson(raw.toUtf8());
		if (doc.isArray()) {
			const auto arr = doc.array();
			s.snippets.reserve(arr.size());
			for (const auto &val : arr) {
				if (!val.isObject()) {
					continue;
				}
				const auto obj = val.toObject();
				const auto trig = normalizeTrigger(
					obj.value(QStringLiteral("trigger")).toString());
				const auto body = obj.value(QStringLiteral("body")).toString();
				if (!trig.isEmpty()) {
					s.snippets.push_back({ trig, body });
				}
			}
		}
	}
	const auto seeded = s.store.value(
		QString::fromUtf8(kKeySnippetsSeeded),
		false).toBool();
	if (s.snippets.isEmpty() && !seeded) {
		s.snippets = {
			{ QStringLiteral(";date"), QStringLiteral("{date}") },
			{ QStringLiteral(";time"), QStringLiteral("{time}") },
			{ QStringLiteral(";clip"), QStringLiteral("{clipboard}") },
			{ QStringLiteral(";shrug"), QString::fromUtf8("\xC2\xAF\\_(\xE3\x83\x84)_/\xC2\xAF") },
		};
		saveSnippetsLocked(s);
	}
}

void loadCrmTagsLocked(NextGenState &s) {
	s.crmTags.clear();
	const auto raw = s.store.value(
		QString::fromUtf8(kKeyCrmTagsJson)).toString();
	if (raw.trimmed().isEmpty()) {
		return;
	}
	const auto doc = QJsonDocument::fromJson(raw.toUtf8());
	if (!doc.isArray()) {
		return;
	}
	for (const auto &val : doc.array()) {
		if (!val.isObject()) {
			continue;
		}
		const auto obj = val.toObject();
		const auto accountId = static_cast<AccountId>(
			obj.value(QStringLiteral("accountId")).toInteger(0));
		const auto peerId = static_cast<PeerId>(
			obj.value(QStringLiteral("peerId")).toInteger(0));
		const auto label = obj.value(QStringLiteral("label")).toString().trimmed();
		const auto color = QColor(obj.value(QStringLiteral("color")).toString());
		if (accountId != 0 && peerId != 0 && !label.isEmpty()) {
			s.crmTags.insert_or_assign(
				PeerKey{ accountId, peerId },
				PeerCrmTagInfo{
					label,
					color.isValid() ? color : QColor(0x33, 0x90, 0xEC),
				});
		}
	}
}

void saveCrmTagsLocked(NextGenState &s) {
	QJsonArray arr;
	for (const auto &[key, info] : s.crmTags) {
		QJsonObject obj;
		obj.insert(
			QStringLiteral("accountId"),
			static_cast<qint64>(key.accountId));
		obj.insert(
			QStringLiteral("peerId"),
			static_cast<qint64>(key.peerId));
		obj.insert(QStringLiteral("label"), info.label);
		obj.insert(
			QStringLiteral("color"),
			info.color.isValid()
				? info.color.name(QColor::HexArgb)
				: QStringLiteral("#ff3390ec"));
		arr.append(obj);
	}
	s.store.setValue(
		QString::fromUtf8(kKeyCrmTagsJson),
		QString::fromUtf8(QJsonDocument(arr).toJson(QJsonDocument::Compact)));
	s.store.sync();
}

void loadStreamerWhitelistLocked(NextGenState &s) {
	s.streamerWhitelist.clear();
	const auto raw = s.store.value(
		QString::fromUtf8(kKeyStreamerWhitelistJson)).toString();
	if (!raw.trimmed().isEmpty()) {
		const auto doc = QJsonDocument::fromJson(raw.toUtf8());
		if (doc.isArray()) {
			for (const auto &val : doc.array()) {
				if (!val.isObject()) {
					continue;
				}
				const auto obj = val.toObject();
				const auto accountId = static_cast<AccountId>(
					obj.value(QStringLiteral("accountId")).toInteger(0));
				const auto peerId = static_cast<PeerId>(
					obj.value(QStringLiteral("peerId")).toInteger(0));
				if (accountId != 0 && peerId != 0) {
					s.streamerWhitelist.insert(PeerKey{ accountId, peerId });
				}
			}
		}
	}
	gHasAnyStreamerWhitelist.store(
		!s.streamerWhitelist.empty(),
		std::memory_order_release);
}

void saveStreamerWhitelistLocked(NextGenState &s) {
	QVector<PeerKey> sorted;
	sorted.reserve(static_cast<qsizetype>(s.streamerWhitelist.size()));
	for (const auto &key : s.streamerWhitelist) {
		sorted.push_back(key);
	}
	std::sort(
		sorted.begin(),
		sorted.end(),
		[](const PeerKey &a, const PeerKey &b) {
			return (a.accountId != b.accountId)
				? (a.accountId < b.accountId)
				: (a.peerId < b.peerId);
		});
	QJsonArray arr;
	for (const auto &key : sorted) {
		QJsonObject obj;
		obj.insert(
			QStringLiteral("accountId"),
			static_cast<qint64>(key.accountId));
		obj.insert(
			QStringLiteral("peerId"),
			static_cast<qint64>(key.peerId));
		arr.append(obj);
	}
	s.store.setValue(
		QString::fromUtf8(kKeyStreamerWhitelistJson),
		QString::fromUtf8(QJsonDocument(arr).toJson(QJsonDocument::Compact)));
	s.store.sync();
	gHasAnyStreamerWhitelist.store(
		!s.streamerWhitelist.empty(),
		std::memory_order_release);
}

[[nodiscard]] QStringList defaultPinnedPeerMenuActions() {
	// Keep the peer context menu uncluttered by default; all Spark actions live
	// cleanly inside the single compact "Spark Tools ->" submenu unless pinned by user.
	return {};
}

[[nodiscard]] QStringList normalizePeerMenuActions(const QStringList &actionIds) {
	QStringList out;
	out.reserve(actionIds.size());
	for (const auto &raw : actionIds) {
		const auto id = raw.trimmed().toLower();
		if (!id.isEmpty() && !out.contains(id)) {
			out.push_back(id);
		}
	}
	return out;
}

void loadPinnedPeerMenuActionsLocked(NextGenState &s) {
	const auto key = QString::fromUtf8(kKeyPeerMenuPins);
	const auto configured = s.store.value(
		QString::fromUtf8(kKeyPeerMenuPinsConfigured),
		false).toBool();
	if (!configured && !s.store.contains(key)) {
		s.pinnedPeerMenuActions = defaultPinnedPeerMenuActions();
		return;
	}
	s.pinnedPeerMenuActions = normalizePeerMenuActions(
		s.store.value(key).toStringList());
}

void savePinnedPeerMenuActionsLocked(NextGenState &s) {
	s.store.setValue(
		QString::fromUtf8(kKeyPeerMenuPins),
		s.pinnedPeerMenuActions);
	s.store.setValue(
		QString::fromUtf8(kKeyPeerMenuPinsConfigured),
		true);
	s.store.sync();
}

void loadCustomHotkeysLocked(NextGenState &s) {
	s.customHotkeys.clear();
	const auto raw = s.store.value(
		QString::fromUtf8(kKeyCustomHotkeysJson)).toString();
	if (raw.trimmed().isEmpty()) {
		return;
	}
	const auto doc = QJsonDocument::fromJson(raw.toUtf8());
	if (!doc.isObject()) {
		return;
	}
	const auto obj = doc.object();
	for (auto it = obj.constBegin(); it != obj.constEnd(); ++it) {
		const auto id = it.key().trimmed();
		const auto seq = it.value().toString().trimmed();
		if (!id.isEmpty() && !seq.isEmpty()) {
			s.customHotkeys.insert(id, seq);
		}
	}
}

void saveCustomHotkeysLocked(NextGenState &s) {
	QJsonObject obj;
	for (auto it = s.customHotkeys.cbegin(); it != s.customHotkeys.cend(); ++it) {
		obj.insert(it.key(), it.value());
	}
	s.store.setValue(
		QString::fromUtf8(kKeyCustomHotkeysJson),
		QString::fromUtf8(QJsonDocument(obj).toJson(QJsonDocument::Compact)));
	s.store.sync();
}

template <typename T>
void writeSettingValue(
		const char *key,
		const T &value,
		const char *eventKey = kEventChanged,
		const char *extraEventKey = nullptr) {
	{
		auto &s = state();
		const std::lock_guard lock(s.mutex);
		s.store.setValue(QString::fromUtf8(key), QVariant::fromValue(value));
		s.store.sync();
	}
	if (eventKey && std::string_view(eventKey) != std::string_view(kEventChanged)) {
		publishEvent(eventKey);
	}
	if (extraEventKey
		&& std::string_view(extraEventKey) != std::string_view(kEventChanged)
		&& (!eventKey || std::string_view(extraEventKey) != std::string_view(eventKey))) {
		publishEvent(extraEventKey);
	}
	publishEvent(kEventChanged);
}

// ---- #5 Keyboard Layout Maps (QWERTY <-> ЙЦУКЕН) --------------------------

[[nodiscard]] const std::unordered_map<char16_t, char16_t> &enToRuMap() {
	static const std::unordered_map<char16_t, char16_t> kMap = {
		{ u'q', u'\u0439' }, { u'w', u'\u0446' }, { u'e', u'\u0443' }, { u'r', u'\u043a' },
		{ u't', u'\u0435' }, { u'y', u'\u043d' }, { u'u', u'\u0433' }, { u'i', u'\u0448' },
		{ u'o', u'\u0449' }, { u'p', u'\u0437' }, { u'[', u'\u0445' }, { u']', u'\u044a' },
		{ u'a', u'\u0444' }, { u's', u'\u044b' }, { u'd', u'\u0432' }, { u'f', u'\u0430' },
		{ u'g', u'\u043f' }, { u'h', u'\u0440' }, { u'j', u'\u043e' }, { u'k', u'\u043b' },
		{ u'l', u'\u0434' }, { u';', u'\u0436' }, { u'\'', u'\u044d' },
		{ u'z', u'\u044f' }, { u'x', u'\u0447' }, { u'c', u'\u0441' }, { u'v', u'\u043c' },
		{ u'b', u'\u0438' }, { u'n', u'\u0442' }, { u'm', u'\u044c' }, { u',', u'\u0431' },
		{ u'.', u'\u044e' }, { u'/', u'.' }, { u'`', u'\u0451' },

		{ u'Q', u'\u0419' }, { u'W', u'\u0426' }, { u'E', u'\u0423' }, { u'R', u'\u041a' },
		{ u'T', u'\u0415' }, { u'Y', u'\u041d' }, { u'U', u'\u0413' }, { u'I', u'\u0428' },
		{ u'O', u'\u0429' }, { u'P', u'\u0417' }, { u'{', u'\u0425' }, { u'}', u'\u042a' },
		{ u'A', u'\u0424' }, { u'S', u'\u042b' }, { u'D', u'\u0412' }, { u'F', u'\u0410' },
		{ u'G', u'\u041f' }, { u'H', u'\u0420' }, { u'J', u'\u041e' }, { u'K', u'\u041b' },
		{ u'L', u'\u0414' }, { u':', u'\u0416' }, { u'"', u'\u042d' },
		{ u'Z', u'\u042f' }, { u'X', u'\u0427' }, { u'C', u'\u0421' }, { u'V', u'\u041c' },
		{ u'B', u'\u0418' }, { u'N', u'\u0422' }, { u'M', u'\u042c' }, { u'<', u'\u0411' },
		{ u'>', u'\u042e' }, { u'?', u',' }, { u'~', u'\u0401' },

		{ u'@', u'"' }, { u'#', u'\u2116' }, { u'$', u';' }, { u'^', u':' }, { u'&', u'?' },
	};
	return kMap;
}

[[nodiscard]] const std::unordered_map<char16_t, char16_t> &ruToEnMap() {
	static const std::unordered_map<char16_t, char16_t> kMap = {
		{ u'\u0439', u'q' }, { u'\u0446', u'w' }, { u'\u0443', u'e' }, { u'\u043a', u'r' },
		{ u'\u0435', u't' }, { u'\u043d', u'y' }, { u'\u0433', u'u' }, { u'\u0448', u'i' },
		{ u'\u0449', u'o' }, { u'\u0437', u'p' }, { u'\u0445', u'[' }, { u'\u044a', u']' },
		{ u'\u0444', u'a' }, { u'\u044b', u's' }, { u'\u0432', u'd' }, { u'\u0430', u'f' },
		{ u'\u043f', u'g' }, { u'\u0440', u'h' }, { u'\u043e', u'j' }, { u'\u043b', u'k' },
		{ u'\u0434', u'l' }, { u'\u0436', u';' }, { u'\u044d', u'\'' },
		{ u'\u044f', u'z' }, { u'\u0447', u'x' }, { u'\u0441', u'c' }, { u'\u043c', u'v' },
		{ u'\u0438', u'b' }, { u'\u0442', u'n' }, { u'\u044c', u'm' }, { u'\u0431', u',' },
		{ u'\u044e', u'.' }, { u'.', u'/' }, { u'\u0451', u'`' },

		{ u'\u0419', u'Q' }, { u'\u0426', u'W' }, { u'\u0423', u'E' }, { u'\u041a', u'R' },
		{ u'\u0415', u'T' }, { u'\u041d', u'Y' }, { u'\u0413', u'U' }, { u'\u0428', u'I' },
		{ u'\u0429', u'O' }, { u'\u0417', u'P' }, { u'\u0425', u'{' }, { u'\u042a', u'}' },
		{ u'\u0424', u'A' }, { u'\u042b', u'S' }, { u'\u0412', u'D' }, { u'\u0410', u'F' },
		{ u'\u041f', u'G' }, { u'\u0420', u'H' }, { u'\u041e', u'J' }, { u'\u041b', u'K' },
		{ u'\u0414', u'L' }, { u'\u0416', u':' }, { u'\u042d', u'"' },
		{ u'\u042f', u'Z' }, { u'\u0427', u'X' }, { u'\u0421', u'C' }, { u'\u041c', u'V' },
		{ u'\u0418', u'B' }, { u'\u0422', u'N' }, { u'\u042c', u'M' }, { u'\u0411', u'<' },
		{ u'\u042e', u'>' }, { u',', u'?' }, { u'\u0401', u'~' },

		{ u'"', u'@' }, { u'\u2116', u'#' }, { u';', u'$' }, { u':', u'^' }, { u'?', u'&' },
	};
	return kMap;
}

[[nodiscard]] bool isCyrillicLetter(char16_t ch) noexcept {
	return (ch >= 0x0410 && ch <= 0x044F)
		|| ch == 0x0401
		|| ch == 0x0451;
}

[[nodiscard]] bool isAsciiLatinLetter(char16_t ch) noexcept {
	return (ch >= u'a' && ch <= u'z')
		|| (ch >= u'A' && ch <= u'Z');
}

// ---- #19 Link X-Ray Helpers -----------------------------------------------

[[nodiscard]] bool isRawIpHostString(const QString &host) {
	auto trimmed = host.trimmed();
	if (trimmed.startsWith(QChar('[')) && trimmed.endsWith(QChar(']'))) {
		trimmed = trimmed.mid(1, trimmed.size() - 2);
	}
	if (trimmed.isEmpty()) {
		return false;
	}
#if defined(SPARK_DESKTOP_BUILD)
	QHostAddress addr;
	return addr.setAddress(trimmed);
#else
	static const QRegularExpression ipv4(
		QStringLiteral("^\\d{1,3}(\\.\\d{1,3}){3}$"));
	if (ipv4.match(trimmed).hasMatch()) {
		return true;
	}
	return trimmed.contains(QChar(':'));
#endif
}

[[nodiscard]] bool hasMixedScripts(const QString &host) {
	bool hasLatin = false;
	bool hasCyrillic = false;
	bool hasGreek = false;
	for (const QChar qch : host) {
		const ushort c = qch.unicode();
		if ((c >= 'a' && c <= 'z')
			|| (c >= 'A' && c <= 'Z')
			|| (c >= 0x00C0 && c <= 0x024F)) {
			hasLatin = true;
		} else if (c >= 0x0400 && c <= 0x052F) {
			hasCyrillic = true;
		} else if (c >= 0x0370 && c <= 0x03FF) {
			hasGreek = true;
		}
	}
	return (hasCyrillic && hasLatin)
		|| (hasGreek && hasLatin)
		|| (hasCyrillic && hasGreek);
}

[[nodiscard]] QString extractVisibleHostCandidate(const QString &visibleText) {
	auto text = visibleText.trimmed();
	if (text.isEmpty()) {
		return {};
	}
	// Strip common enclosing brackets/quotes.
	while (text.size() >= 2
		&& ((text.front() == QChar('<') && text.back() == QChar('>'))
			|| (text.front() == QChar('(') && text.back() == QChar(')'))
			|| (text.front() == QChar('[') && text.back() == QChar(']'))
			|| (text.front() == QChar('"') && text.back() == QChar('"')))) {
		text = text.mid(1, text.size() - 2).trimmed();
	}
	if (text.isEmpty() || text.contains(QChar(' ')) || text.contains(QChar('\n'))) {
		return {};
	}
	if (text.startsWith(QStringLiteral("tg://"), Qt::CaseInsensitive)
		|| text.startsWith(QStringLiteral("internal:"), Qt::CaseInsensitive)
		|| text.startsWith(QStringLiteral("mailto:"), Qt::CaseInsensitive)) {
		return {};
	}
	const bool hasScheme = text.startsWith(QStringLiteral("http://"), Qt::CaseInsensitive)
		|| text.startsWith(QStringLiteral("https://"), Qt::CaseInsensitive);
	static const QRegularExpression domainLikeRe(
		QStringLiteral("^([\\p{L}0-9-]+\\.)+[\\p{L}]{2,}([:/?#].*)?$"),
		QRegularExpression::UseUnicodePropertiesOption);
	if (!hasScheme && !domainLikeRe.match(text).hasMatch()) {
		return {};
	}
	const auto parsed = QUrl::fromUserInput(text);
	if (!parsed.isValid()) {
		return {};
	}
	auto host = parsed.host(QUrl::PrettyDecoded).toLower();
	while (host.endsWith(QChar('.'))) {
		host.chop(1);
	}
	return host.contains(QChar('.')) ? host : QString();
}

// ---- #21 Peer Identity Log SQLite Store -----------------------------------

constexpr std::string_view kIdentitySchemaSql = R"sql(
PRAGMA journal_mode=WAL;
PRAGMA synchronous=NORMAL;
CREATE TABLE IF NOT EXISTS spark_peer_identity_log (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    account_id INTEGER NOT NULL,
    peer_id INTEGER NOT NULL,
    field TEXT NOT NULL,
    old_value TEXT NOT NULL,
    new_value TEXT NOT NULL,
    changed_at INTEGER NOT NULL
);
CREATE INDEX IF NOT EXISTS idx_spark_peer_identity_lookup
    ON spark_peer_identity_log(account_id, peer_id, id DESC);
)sql";

class IdentityStmt final {
public:
	IdentityStmt(sqlite3 *db, std::string_view sql) {
		_ok = db
			&& sqlite3_prepare_v2(
				db,
				sql.data(),
				static_cast<int>(sql.size()),
				&_stmt,
				nullptr) == SQLITE_OK;
	}

	IdentityStmt(const IdentityStmt &) = delete;
	IdentityStmt &operator=(const IdentityStmt &) = delete;

	~IdentityStmt() {
		if (_stmt) {
			sqlite3_finalize(_stmt);
		}
	}

	[[nodiscard]] bool ok() const noexcept { return _ok; }

	bool bindInt64(int idx, qint64 v) {
		return _ok
			&& sqlite3_bind_int64(_stmt, idx, static_cast<sqlite3_int64>(v)) == SQLITE_OK;
	}

	bool bindText(int idx, const QString &v) {
		if (!_ok) {
			return false;
		}
		const auto utf8 = v.toUtf8();
		return sqlite3_bind_text(
			_stmt,
			idx,
			utf8.constData(),
			static_cast<int>(utf8.size()),
			SQLITE_TRANSIENT) == SQLITE_OK;
	}

	bool exec() {
		return _ok && sqlite3_step(_stmt) == SQLITE_DONE;
	}

	bool row() {
		return _ok && sqlite3_step(_stmt) == SQLITE_ROW;
	}

	[[nodiscard]] qint64 colInt64(int idx) const {
		return static_cast<qint64>(sqlite3_column_int64(_stmt, idx));
	}

	[[nodiscard]] QString colText(int idx) const {
		const auto *ptr = reinterpret_cast<const char *>(
			sqlite3_column_text(_stmt, idx));
		const auto len = sqlite3_column_bytes(_stmt, idx);
		return ptr ? QString::fromUtf8(ptr, len) : QString();
	}

private:
	sqlite3_stmt *_stmt = nullptr;
	bool _ok = false;
};

struct IdentityDb final {
	std::mutex mutex;
	sqlite3 *db = nullptr;

	~IdentityDb() {
		if (db) {
			sqlite3_close_v2(db);
			db = nullptr;
		}
	}

	sqlite3 *ensureOpenLocked() {
		if (db) {
			return db;
		}
		const auto dir = SparkSettings::appDataDir();
		QDir().mkpath(dir);
		const auto dbPath = dir + QStringLiteral("/spark_identity.sqlite");
		const auto utf8Path = dbPath.toUtf8();
		sqlite3 *raw = nullptr;
		const auto rc = sqlite3_open_v2(
			utf8Path.constData(),
			&raw,
			SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE,
			nullptr);
		if (rc != SQLITE_OK || !raw) {
			if (raw) {
				sqlite3_close_v2(raw);
			}
			return nullptr;
		}
		sqlite3_busy_timeout(raw, 3000);
		if (sqlite3_exec(raw, kIdentitySchemaSql.data(), nullptr, nullptr, nullptr)
			!= SQLITE_OK) {
			sqlite3_close_v2(raw);
			return nullptr;
		}
		db = raw;
		return db;
	}
};

IdentityDb &identityDb() {
	static IdentityDb instance;
	return instance;
}

// ---- #35 Local Authenticated Named-Pipe IPC -------------------------------

#if defined(SPARK_DESKTOP_BUILD)

[[nodiscard]] bool constantTimeEquals(
		const QByteArray &a,
		const QByteArray &b) noexcept {
	if (a.isEmpty() || a.size() != b.size()) {
		return false;
	}
	unsigned char diff = 0;
	for (qsizetype i = 0; i < a.size(); ++i) {
		diff |= static_cast<unsigned char>(a.at(i) ^ b.at(i));
	}
	return diff == 0;
}

[[nodiscard]] QByteArray ensureIpcToken() {
	const auto tokenPath = localIpcTokenFilePath();
	QFile existing(tokenPath);
	if (existing.exists() && existing.open(QIODevice::ReadOnly)) {
		const auto raw = existing.readAll().trimmed().toLower();
		if (raw.size() == 64) {
			bool validHex = true;
			for (const char ch : raw) {
				if (!((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f'))) {
					validHex = false;
					break;
				}
			}
			if (validHex) {
				return raw;
			}
		}
	}
	QDir().mkpath(QFileInfo(tokenPath).absolutePath());
	QByteArray randomBytes(32, Qt::Uninitialized);
	auto *rng = QRandomGenerator::system();
	for (int i = 0; i < 32; i += 4) {
		const quint32 v = rng->generate();
		randomBytes[i] = static_cast<char>(v & 0xFF);
		randomBytes[i + 1] = static_cast<char>((v >> 8) & 0xFF);
		randomBytes[i + 2] = static_cast<char>((v >> 16) & 0xFF);
		randomBytes[i + 3] = static_cast<char>((v >> 24) & 0xFF);
	}
	const auto hexToken = randomBytes.toHex();
	QFile out(tokenPath);
	if (out.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
		out.write(hexToken);
		out.flush();
		out.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
	}
	return hexToken;
}

class LocalIpcController final : public QObject {
public:
	static LocalIpcController &instance() {
		static LocalIpcController controller;
		return controller;
	}

	void sync() {
		if (!QCoreApplication::instance()) {
			return;
		}
		if (!localIpcEnabled()) {
			stop();
			return;
		}
		start();
	}

private:
	LocalIpcController() = default;

	~LocalIpcController() override {
		stop();
	}

	void start() {
		_token = ensureIpcToken();
		if (!_server) {
			_server = std::make_unique<QLocalServer>(this);
			_server->setSocketOptions(QLocalServer::UserAccessOption);
			connect(
				_server.get(),
				&QLocalServer::newConnection,
				this,
				&LocalIpcController::onNewConnection);
		}
		if (_server->isListening()) {
			return;
		}
		const auto pipeName = localIpcPipeName();
		if (!_server->listen(pipeName)) {
			QLocalServer::removeServer(pipeName);
			_server->listen(pipeName);
		}
	}

	void stop() {
		for (auto it = _buffers.begin(); it != _buffers.end(); ++it) {
			if (auto *sock = it.key()) {
				sock->disconnect(this);
				sock->close();
				sock->deleteLater();
			}
		}
		_buffers.clear();
		if (_server) {
			if (_server->isListening()) {
				_server->close();
			}
			_server.reset();
		}
	}

	void onNewConnection() {
		if (!_server) {
			return;
		}
		while (auto *socket = _server->nextPendingConnection()) {
			_buffers.insert(socket, QByteArray());
			connect(
				socket,
				&QLocalSocket::readyRead,
				this,
				[this, socket] { onReadyRead(socket); });
			connect(
				socket,
				&QLocalSocket::disconnected,
				this,
				[this, socket] {
					_buffers.remove(socket);
					socket->deleteLater();
				});
		}
	}

	void onReadyRead(QLocalSocket *socket) {
		auto it = _buffers.find(socket);
		if (it == _buffers.end()) {
			return;
		}
		auto &buf = it.value();
		buf.append(socket->readAll());
		if (buf.size() > kMaxIpcLineBytes) {
			sendJson(socket, QJsonObject{
				{ QStringLiteral("ok"), false },
				{ QStringLiteral("error"), QStringLiteral("payload_too_large") },
			});
			socket->disconnectFromServer();
			return;
		}
		while (true) {
			const auto nl = buf.indexOf('\n');
			if (nl < 0) {
				break;
			}
			const auto line = buf.left(nl).trimmed();
			buf.remove(0, nl + 1);
			if (!line.isEmpty()) {
				handleLine(socket, line);
			}
		}
	}

	void sendJson(QLocalSocket *socket, const QJsonObject &obj) {
		if (!socket || socket->state() != QLocalSocket::ConnectedState) {
			return;
		}
		auto payload = QJsonDocument(obj).toJson(QJsonDocument::Compact);
		payload.append('\n');
		socket->write(payload);
		socket->flush();
	}

	void handleLine(QLocalSocket *socket, const QByteArray &line) {
		QJsonParseError err;
		const auto doc = QJsonDocument::fromJson(line, &err);
		if (err.error != QJsonParseError::NoError || !doc.isObject()) {
			sendJson(socket, QJsonObject{
				{ QStringLiteral("ok"), false },
				{ QStringLiteral("error"), QStringLiteral("invalid_json") },
			});
			return;
		}
		const auto obj = doc.object();
		const auto providedToken = obj.value(QStringLiteral("token"))
			.toString()
			.trimmed()
			.toLower()
			.toUtf8();
		if (!constantTimeEquals(providedToken, _token)) {
			sendJson(socket, QJsonObject{
				{ QStringLiteral("ok"), false },
				{ QStringLiteral("error"), QStringLiteral("unauthorized") },
			});
			return;
		}

		const auto cmd = obj.value(QStringLiteral("cmd")).toString().trimmed();
		if (cmd == QStringLiteral("ping")) {
			sendJson(socket, QJsonObject{
				{ QStringLiteral("ok"), true },
				{ QStringLiteral("pong"), true },
			});
			return;
		}

		if (cmd == QStringLiteral("status")) {
			int accountsCount = 0;
			if (Core::IsAppLaunched()
				&& !Core::Quitting()
				&& Core::App().domain().started()) {
				for (const auto &entry : Core::App().domain().accounts()) {
					if (entry.account && entry.account->maybeSession()) {
						++accountsCount;
					}
				}
			}
			const auto ghostMask = SparkSettings::ghostSubModes();
			sendJson(socket, QJsonObject{
				{ QStringLiteral("ok"), true },
				{ QStringLiteral("ghost"), ghostMask != 0 },
				{ QStringLiteral("ghostMask"), static_cast<int>(ghostMask) },
				{ QStringLiteral("streamer"), SparkSettings::streamerMode() },
				{ QStringLiteral("selectiveBlur"), shouldBlurSidebarNow() },
				{ QStringLiteral("accounts"), accountsCount },
			});
			return;
		}

		if (cmd == QStringLiteral("set_ghost")) {
			const auto enabled = obj.value(QStringLiteral("enabled")).toBool(true);
			SparkSettings::setGhostSubModes(
				enabled ? kAllGhostSubModes : GhostSubModes{ 0 });
			sendJson(socket, QJsonObject{
				{ QStringLiteral("ok"), true },
				{ QStringLiteral("ghost"), enabled },
			});
			return;
		}

		if (cmd == QStringLiteral("set_streamer")) {
			const auto enabled = obj.value(QStringLiteral("enabled")).toBool(true);
			SparkSettings::setStreamerMode(enabled);
			updateAllWindowsOnMain();
			sendJson(socket, QJsonObject{
				{ QStringLiteral("ok"), true },
				{ QStringLiteral("streamer"), enabled },
			});
			return;
		}

		if (cmd == QStringLiteral("unread_summary")) {
			int unreadChats = 0;
			int unreadMessages = 0;
			int unreadBadge = 0;
			if (Core::IsAppLaunched()
				&& !Core::Quitting()
				&& Core::App().domain().started()) {
				for (const auto &entry : Core::App().domain().accounts()) {
					if (!entry.account) {
						continue;
					}
					if (const auto *session = entry.account->maybeSession()) {
						const auto st = session->data().chatsList()->unreadState();
						unreadChats += st.chats + st.chatsMuted;
						unreadMessages += st.messages + st.messagesMuted;
						unreadBadge += session->data().unreadBadge();
					}
				}
			}
			sendJson(socket, QJsonObject{
				{ QStringLiteral("ok"), true },
				{ QStringLiteral("unreadChats"), unreadChats },
				{ QStringLiteral("unreadMessages"), unreadMessages },
				{ QStringLiteral("unreadBadge"), unreadBadge },
			});
			return;
		}

		if (cmd == QStringLiteral("open_peer")) {
			qint64 peerIdVal = obj.value(QStringLiteral("peer_id")).toInteger(0);
			if (peerIdVal == 0 && obj.value(QStringLiteral("peer_id")).isString()) {
				peerIdVal = obj.value(QStringLiteral("peer_id")).toString().toLongLong();
			}
			bool opened = false;
			if (peerIdVal != 0
				&& Core::IsAppLaunched()
				&& !Core::Quitting()
				&& Core::App().domain().started()) {
				const auto tryOpenOnSession = [&](Main::Session *session) -> bool {
					if (!session) {
						return false;
					}
					auto *peer = session->data().peerLoaded(::PeerId(peerIdVal));
					if (!peer) {
						return false;
					}
					auto *controller = session->tryResolveWindow();
					if (!controller) {
						if (auto *win = Core::App().activePrimaryWindow()) {
							if (auto *sc = win->sessionController()) {
								if (&sc->session() == session) {
									controller = sc;
								}
							}
						}
					}
					if (!controller) {
						return false;
					}
					controller->window().activate();
					controller->showPeerHistory(
						peer,
						::Window::SectionShow(),
						::ShowAtUnreadMsgId);
					return true;
				};
				if (auto *activeSession = Core::App().domain().active().maybeSession()) {
					opened = tryOpenOnSession(activeSession);
				}
				if (!opened) {
					for (const auto &entry : Core::App().domain().accounts()) {
						if (entry.account && tryOpenOnSession(entry.account->maybeSession())) {
							opened = true;
							break;
						}
					}
				}
			}
			sendJson(socket, QJsonObject{
				{ QStringLiteral("ok"), opened },
				{ QStringLiteral("opened"), opened },
				{ QStringLiteral("peer_id"), peerIdVal },
			});
			return;
		}

		sendJson(socket, QJsonObject{
			{ QStringLiteral("ok"), false },
			{ QStringLiteral("error"), QStringLiteral("unknown_command") },
		});
	}

	std::unique_ptr<QLocalServer> _server;
	QByteArray _token;
	QHash<QLocalSocket*, QByteArray> _buffers;
};

#endif // SPARK_DESKTOP_BUILD

} // namespace

void ensureInitialized() {
	if (gInitialized.load(std::memory_order_acquire)) {
		return;
	}
	{
		auto &s = state();
		const std::lock_guard lock(s.mutex);
		if (gInitialized.load(std::memory_order_relaxed)) {
			return;
		}
		gPuntoShortcutEnabled.store(
			s.store.value(QString::fromUtf8(kKeyPuntoShortcut), true).toBool(),
			std::memory_order_release);
		gTextSnippetsEnabled.store(
			s.store.value(QString::fromUtf8(kKeyTextSnippets), true).toBool(),
			std::memory_order_release);
		gAutoTrimVoiceSilence.store(
			s.store.value(QString::fromUtf8(kKeyAutoTrimVoice), false).toBool(),
			std::memory_order_release);
		gVoicePitchSemitones.store(
			std::clamp(
				s.store.value(QString::fromUtf8(kKeyVoicePitch), 0).toInt(),
				-6,
				6),
			std::memory_order_release);
		gSelectiveStreamerBlur.store(
			s.store.value(QString::fromUtf8(kKeySelectiveBlur), false).toBool(),
			std::memory_order_release);
		gAutoDetectStreamingApps.store(
			s.store.value(QString::fromUtf8(kKeyAutoDetectStream), false).toBool(),
			std::memory_order_release);
		gStreamerBlurChatMedia.store(
			s.store.value(QString::fromUtf8(kKeyStreamerBlurChatMedia), false).toBool(),
			std::memory_order_release);
		gLinkXrayEnabled.store(
			s.store.value(QString::fromUtf8(kKeyLinkXray), true).toBool(),
			std::memory_order_release);
		gStripOutgoingMetadata.store(
			s.store.value(QString::fromUtf8(kKeyStripMetadata), true).toBool(),
			std::memory_order_release);
		gPeerIdentityLogEnabled.store(
			s.store.value(QString::fromUtf8(kKeyPeerIdentityLog), true).toBool(),
			std::memory_order_release);
		gShowStickyNoteBarInChat.store(
			s.store.value(QString::fromUtf8(kKeyStickyBarInChat), true).toBool(),
			std::memory_order_release);
		gPersonaShieldEnabled.store(
			s.store.value(QString::fromUtf8(kKeyPersonaShield), false).toBool(),
			std::memory_order_release);
		gConfirmPublicGroupSend.store(
			s.store.value(QString::fromUtf8(kKeyConfirmPublicGroup), false).toBool(),
			std::memory_order_release);
		gLocalIpcEnabled.store(
			s.store.value(QString::fromUtf8(kKeyLocalIpcEnabled), false).toBool(),
			std::memory_order_release);
		gShowQuickHudStrip.store(
			s.store.value(QString::fromUtf8(kKeyQuickHud), true).toBool(),
			std::memory_order_release);
		gShowDrawerQuickToggles.store(
			s.store.value(QString::fromUtf8(kKeyDrawerQuickToggles), true).toBool(),
			std::memory_order_release);
		gFullSidebarMode.store(
			s.store.value(QString::fromUtf8(kKeyFullSidebarMode), false).toBool(),
			std::memory_order_release);
		gHideSnoozedInChatList.store(
			s.store.value(QString::fromUtf8(kKeySnoozeHideInList), true).toBool(),
			std::memory_order_release);

		loadSnoozesLocked(s);
		loadSnippetsLocked(s);
		loadCrmTagsLocked(s);
		loadStreamerWhitelistLocked(s);
		loadPinnedPeerMenuActionsLocked(s);
		loadCustomHotkeysLocked(s);
		gInitialized.store(true, std::memory_order_release);
	}
#if defined(SPARK_DESKTOP_BUILD)
	if (gLocalIpcEnabled.load(std::memory_order_acquire)) {
		syncLocalIpcServer();
	}
#endif // SPARK_DESKTOP_BUILD
}

// ---- #4 Inbox Triage / Snooze Chat ----------------------------------------

void snoozeChat(
		AccountId accountId,
		PeerId peerId,
		qint64 wakeAtUnixMs,
		const QString &peerTitle) {
	ensureInitialized();
	if (accountId == 0 || peerId == 0) {
		return;
	}
	if (wakeAtUnixMs <= 0) {
		unsnoozeChat(accountId, peerId);
		return;
	}
	{
		auto &s = state();
		const std::lock_guard lock(s.mutex);
		bool updated = false;
		for (auto &entry : s.snoozes) {
			if (entry.accountId == accountId && entry.peerId == peerId) {
				entry.wakeAtUnixMs = wakeAtUnixMs;
				if (!peerTitle.isEmpty()) {
					entry.peerTitle = peerTitle;
				}
				updated = true;
				break;
			}
		}
		if (!updated) {
			s.snoozes.push_back(SnoozedChatEntry{
				accountId,
				peerId,
				wakeAtUnixMs,
				peerTitle,
			});
		}
		std::sort(
			s.snoozes.begin(),
			s.snoozes.end(),
			[](const SnoozedChatEntry &a, const SnoozedChatEntry &b) {
				return a.wakeAtUnixMs < b.wakeAtUnixMs;
			});
		saveSnoozesLocked(s);
	}
	publishEvent(kEventChanged);
}

void unsnoozeChat(AccountId accountId, PeerId peerId) {
	ensureInitialized();
	if (accountId == 0 || peerId == 0) {
		return;
	}
	bool changed = false;
	{
		auto &s = state();
		const std::lock_guard lock(s.mutex);
		const auto before = s.snoozes.size();
		s.snoozes.erase(
			std::remove_if(
				s.snoozes.begin(),
				s.snoozes.end(),
				[&](const SnoozedChatEntry &e) {
					return e.accountId == accountId && e.peerId == peerId;
				}),
			s.snoozes.end());
		changed = (s.snoozes.size() != before);
		if (changed) {
			saveSnoozesLocked(s);
		}
	}
	if (changed) {
		publishEvent(kEventChanged);
	}
}

bool isChatSnoozed(AccountId accountId, PeerId peerId) {
	ensureInitialized();
	if (!gHasAnySnoozes.load(std::memory_order_acquire)
		|| accountId == 0
		|| peerId == 0) {
		return false;
	}
	const auto nowMs = QDateTime::currentMSecsSinceEpoch();
	auto &s = state();
	const std::lock_guard lock(s.mutex);
	for (const auto &entry : s.snoozes) {
		if (entry.accountId == accountId && entry.peerId == peerId) {
			return entry.wakeAtUnixMs > nowMs;
		}
	}
	return false;
}

qint64 chatSnoozedUntil(AccountId accountId, PeerId peerId) {
	ensureInitialized();
	if (!gHasAnySnoozes.load(std::memory_order_acquire)
		|| accountId == 0
		|| peerId == 0) {
		return 0;
	}
	const auto nowMs = QDateTime::currentMSecsSinceEpoch();
	auto &s = state();
	const std::lock_guard lock(s.mutex);
	for (const auto &entry : s.snoozes) {
		if (entry.accountId == accountId && entry.peerId == peerId) {
			return (entry.wakeAtUnixMs > nowMs) ? entry.wakeAtUnixMs : 0;
		}
	}
	return 0;
}

QVector<SnoozedChatEntry> listSnoozedChats(AccountId accountId) {
	ensureInitialized();
	auto &s = state();
	const std::lock_guard lock(s.mutex);
	if (accountId == 0) {
		return s.snoozes;
	}
	QVector<SnoozedChatEntry> result;
	for (const auto &entry : s.snoozes) {
		if (entry.accountId == accountId) {
			result.push_back(entry);
		}
	}
	return result;
}

QVector<SnoozedChatEntry> popDueSnoozedChats(qint64 nowUnixMs) {
	ensureInitialized();
	if (!gHasAnySnoozes.load(std::memory_order_acquire)) {
		return {};
	}
	QVector<SnoozedChatEntry> due;
	{
		auto &s = state();
		const std::lock_guard lock(s.mutex);
		QVector<SnoozedChatEntry> remaining;
		remaining.reserve(s.snoozes.size());
		for (const auto &entry : s.snoozes) {
			if (entry.wakeAtUnixMs <= nowUnixMs) {
				due.push_back(entry);
			} else {
				remaining.push_back(entry);
			}
		}
		if (!due.isEmpty()) {
			s.snoozes = std::move(remaining);
			saveSnoozesLocked(s);
		}
	}
	if (!due.isEmpty()) {
		publishEvent(kEventChanged);
	}
	return due;
}

bool hideSnoozedInChatList() {
	ensureInitialized();
	return gHideSnoozedInChatList.load(std::memory_order_acquire);
}

void setHideSnoozedInChatList(bool enabled) {
	ensureInitialized();
	gHideSnoozedInChatList.store(enabled, std::memory_order_release);
	writeSettingValue(kKeySnoozeHideInList, enabled, kEventSnoozeHideInList);
#if defined(SPARK_DESKTOP_BUILD)
	updateAllWindowsOnMain();
#endif // SPARK_DESKTOP_BUILD
}

// ---- #5 Punto RU<->EN & Smart Snippets ------------------------------------

bool puntoShortcutEnabled() {
	ensureInitialized();
	return gPuntoShortcutEnabled.load(std::memory_order_acquire);
}

void setPuntoShortcutEnabled(bool enabled) {
	ensureInitialized();
	gPuntoShortcutEnabled.store(enabled, std::memory_order_release);
	writeSettingValue(kKeyPuntoShortcut, enabled, kEventPunto);
}

QString flipRuEnKeyboardLayout(const QString &text) {
	if (text.isEmpty()) {
		return text;
	}
	const auto &en2ru = enToRuMap();
	const auto &ru2en = ruToEnMap();

	QString out;
	out.reserve(text.size());

	int idx = 0;
	const int n = text.size();
	while (idx < n) {
		if (text.at(idx).isSpace()) {
			out.append(text.at(idx));
			++idx;
			continue;
		}
		int tokenEnd = idx;
		int cyrillicCount = 0;
		int latinCount = 0;
		while (tokenEnd < n && !text.at(tokenEnd).isSpace()) {
			const auto u = text.at(tokenEnd).unicode();
			if (isCyrillicLetter(u)) {
				++cyrillicCount;
			} else if (isAsciiLatinLetter(u)) {
				++latinCount;
			}
			++tokenEnd;
		}
		const bool flipRuToEn = (cyrillicCount > latinCount);
		const auto &map = flipRuToEn ? ru2en : en2ru;
		for (int i = idx; i < tokenEnd; ++i) {
			const auto u = text.at(i).unicode();
			const auto it = map.find(u);
			if (it != map.end()) {
				out.append(QChar(it->second));
			} else {
				out.append(text.at(i));
			}
		}
		idx = tokenEnd;
	}
	return out;
}

bool textSnippetsEnabled() {
	ensureInitialized();
	return gTextSnippetsEnabled.load(std::memory_order_acquire);
}

void setTextSnippetsEnabled(bool enabled) {
	ensureInitialized();
	gTextSnippetsEnabled.store(enabled, std::memory_order_release);
	writeSettingValue(kKeyTextSnippets, enabled, kEventSnippets);
}

QVector<TextSnippet> listTextSnippets() {
	ensureInitialized();
	auto &s = state();
	const std::lock_guard lock(s.mutex);
	return s.snippets;
}

void upsertTextSnippet(const QString &trigger, const QString &body) {
	ensureInitialized();
	const auto trig = normalizeTrigger(trigger);
	if (trig.isEmpty()) {
		return;
	}
	{
		auto &s = state();
		const std::lock_guard lock(s.mutex);
		bool found = false;
		for (auto &sn : s.snippets) {
			if (sn.trigger.compare(trig, Qt::CaseInsensitive) == 0) {
				sn.trigger = trig;
				sn.body = body;
				found = true;
				break;
			}
		}
		if (!found) {
			s.snippets.push_back(TextSnippet{ trig, body });
		}
		saveSnippetsLocked(s);
	}
	publishEvent(kEventSnippets);
	publishEvent(kEventChanged);
}

void removeTextSnippet(const QString &trigger) {
	ensureInitialized();
	const auto trig = normalizeTrigger(trigger);
	if (trig.isEmpty()) {
		return;
	}
	bool changed = false;
	{
		auto &s = state();
		const std::lock_guard lock(s.mutex);
		const auto before = s.snippets.size();
		s.snippets.erase(
			std::remove_if(
				s.snippets.begin(),
				s.snippets.end(),
				[&](const TextSnippet &sn) {
					return sn.trigger.compare(trig, Qt::CaseInsensitive) == 0;
				}),
			s.snippets.end());
		changed = (s.snippets.size() != before);
		if (changed) {
			saveSnippetsLocked(s);
		}
	}
	if (changed) {
		publishEvent(kEventSnippets);
		publishEvent(kEventChanged);
	}
}

QString tryExpandTrailingSnippet(
		const QString &fullText,
		const QString &peerName,
		const QString &myName,
		bool *expandedOut) {
	if (expandedOut) {
		*expandedOut = false;
	}
	ensureInitialized();
	if (!gTextSnippetsEnabled.load(std::memory_order_acquire)
		|| fullText.isEmpty()) {
		return fullText;
	}
	int tokenStart = fullText.size();
	while (tokenStart > 0 && !fullText.at(tokenStart - 1).isSpace()) {
		--tokenStart;
	}
	const auto trailing = fullText.mid(tokenStart);
	if (!trailing.startsWith(QChar(';')) || trailing.size() < 2) {
		return fullText;
	}

	QString matchedBody;
	bool matched = false;
	{
		auto &s = state();
		const std::lock_guard lock(s.mutex);
		for (const auto &sn : s.snippets) {
			if (sn.trigger.compare(trailing, Qt::CaseInsensitive) == 0) {
				matchedBody = sn.body;
				matched = true;
				break;
			}
		}
	}
	if (!matched) {
		return fullText;
	}

	if (matchedBody.contains(QStringLiteral("{date}"))) {
		matchedBody.replace(
			QStringLiteral("{date}"),
			QDate::currentDate().toString(Qt::ISODate));
	}
	if (matchedBody.contains(QStringLiteral("{time}"))) {
		matchedBody.replace(
			QStringLiteral("{time}"),
			QTime::currentTime().toString(QStringLiteral("HH:mm")));
	}
	if (matchedBody.contains(QStringLiteral("{peer_name}"))) {
		matchedBody.replace(QStringLiteral("{peer_name}"), peerName);
	}
	if (matchedBody.contains(QStringLiteral("{my_name}"))) {
		matchedBody.replace(QStringLiteral("{my_name}"), myName);
	}
	if (matchedBody.contains(QStringLiteral("{clipboard}"))) {
		QString clipText;
		if (const auto *clip = QGuiApplication::clipboard()) {
			clipText = clip->text();
		}
		matchedBody.replace(QStringLiteral("{clipboard}"), clipText);
	}

	if (expandedOut) {
		*expandedOut = true;
	}
	return fullText.left(tokenStart) + matchedBody;
}

// ---- #14 Microphone / Outgoing Voice Post-Processing ----------------------

bool autoTrimVoiceSilence() {
	ensureInitialized();
	return gAutoTrimVoiceSilence.load(std::memory_order_acquire);
}

void setAutoTrimVoiceSilence(bool enabled) {
	ensureInitialized();
	gAutoTrimVoiceSilence.store(enabled, std::memory_order_release);
	writeSettingValue(kKeyAutoTrimVoice, enabled, kEventAutoTrimVoice);
}

int voicePitchSemitones() {
	ensureInitialized();
	return gVoicePitchSemitones.load(std::memory_order_acquire);
}

void setVoicePitchSemitones(int semitones) {
	ensureInitialized();
	const auto clamped = std::clamp(semitones, -6, 6);
	gVoicePitchSemitones.store(clamped, std::memory_order_release);
	writeSettingValue(kKeyVoicePitch, clamped, kEventVoicePitch);
}

// ---- #17 Selective Smart Streamer Blur & Auto-OBS -------------------------

bool selectiveStreamerBlur() {
	ensureInitialized();
	return gSelectiveStreamerBlur.load(std::memory_order_acquire);
}

void setSelectiveStreamerBlur(bool enabled) {
	ensureInitialized();
	gSelectiveStreamerBlur.store(enabled, std::memory_order_release);
	writeSettingValue(kKeySelectiveBlur, enabled, kEventSelectiveBlur);
#if defined(SPARK_DESKTOP_BUILD)
	updateAllWindowsOnMain();
#endif // SPARK_DESKTOP_BUILD
}

bool autoDetectStreamingApps() {
	ensureInitialized();
	return gAutoDetectStreamingApps.load(std::memory_order_acquire);
}

void setAutoDetectStreamingApps(bool enabled) {
	ensureInitialized();
	gAutoDetectStreamingApps.store(enabled, std::memory_order_release);
	writeSettingValue(kKeyAutoDetectStream, enabled, kEventAutoDetectStream);
	if (enabled) {
		gLastProcessPollMs.store(0, std::memory_order_release);
		pollStreamingProcessesAsync();
	}
#if defined(SPARK_DESKTOP_BUILD)
	updateAllWindowsOnMain();
#endif // SPARK_DESKTOP_BUILD
}

bool isStreamingAppDetectedNow() {
	ensureInitialized();
	return gStreamingDetected.load(std::memory_order_acquire);
}

bool shouldBlurSidebarNow() {
	ensureInitialized();
	const bool selective = gSelectiveStreamerBlur.load(std::memory_order_acquire);
	const bool autoDetected = gAutoDetectStreamingApps.load(std::memory_order_acquire)
		&& gStreamingDetected.load(std::memory_order_acquire);
	if (!selective && !autoDetected) {
		return false;
	}
	return !SparkSettings::streamerMode();
}

void pollStreamingProcessesAsync() {
	ensureInitialized();
#if defined(Q_OS_WIN)
	const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
	const qint64 lastMs = gLastProcessPollMs.load(std::memory_order_acquire);
	if (nowMs - lastMs < kProcessPollThrottleMs) {
		return;
	}
	if (gProcessPollInFlight.exchange(true, std::memory_order_acq_rel)) {
		return;
	}
	gLastProcessPollMs.store(nowMs, std::memory_order_release);

	auto worker = [] {
		bool detected = false;
		const HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
		if (snap != INVALID_HANDLE_VALUE) {
			PROCESSENTRY32W pe{};
			pe.dwSize = sizeof(pe);
			if (Process32FirstW(snap, &pe)) {
				do {
					const auto exe = QString::fromWCharArray(pe.szExeFile);
					if (exe.compare(QStringLiteral("obs64.exe"), Qt::CaseInsensitive) == 0
						|| exe.compare(QStringLiteral("obs32.exe"), Qt::CaseInsensitive) == 0
						|| exe.compare(QStringLiteral("Streamlabs OBS.exe"), Qt::CaseInsensitive) == 0
						|| exe.compare(QStringLiteral("bdcam.exe"), Qt::CaseInsensitive) == 0
						|| exe.compare(QStringLiteral("XSplit.Core.exe"), Qt::CaseInsensitive) == 0) {
						detected = true;
						break;
					}
				} while (Process32NextW(snap, &pe));
			}
			CloseHandle(snap);
		}
		const bool prev = gStreamingDetected.exchange(
			detected,
			std::memory_order_acq_rel);
		gProcessPollInFlight.store(false, std::memory_order_release);
		if (prev != detected
			&& gAutoDetectStreamingApps.load(std::memory_order_acquire)) {
#if defined(SPARK_DESKTOP_BUILD)
			updateAllWindowsOnMain();
#endif // SPARK_DESKTOP_BUILD
		}
	};

#if defined(SPARK_DESKTOP_BUILD)
	crl::async(std::move(worker));
#else
	std::thread(std::move(worker)).detach();
#endif // SPARK_DESKTOP_BUILD
#endif // Q_OS_WIN
}

bool streamerBlurChatMedia() {
	ensureInitialized();
	return gStreamerBlurChatMedia.load(std::memory_order_acquire);
}

void setStreamerBlurChatMedia(bool enabled) {
	ensureInitialized();
	gStreamerBlurChatMedia.store(enabled, std::memory_order_release);
	writeSettingValue(
		kKeyStreamerBlurChatMedia,
		enabled,
		kEventStreamerBlurChatMedia);
#if defined(SPARK_DESKTOP_BUILD)
	updateAllWindowsOnMain();
#endif // SPARK_DESKTOP_BUILD
}

bool isStreamerWhitelisted(AccountId accountId, PeerId peerId) {
	ensureInitialized();
	if (!gHasAnyStreamerWhitelist.load(std::memory_order_acquire)
		|| accountId == 0
		|| peerId == 0) {
		return false;
	}
	auto &s = state();
	const std::lock_guard lock(s.mutex);
	return s.streamerWhitelist.find(PeerKey{ accountId, peerId })
		!= s.streamerWhitelist.end();
}

void setStreamerWhitelisted(
		AccountId accountId,
		PeerId peerId,
		bool whitelisted) {
	ensureInitialized();
	if (accountId == 0 || peerId == 0) {
		return;
	}
	bool changed = false;
	{
		auto &s = state();
		const std::lock_guard lock(s.mutex);
		const PeerKey key{ accountId, peerId };
		if (whitelisted) {
			changed = s.streamerWhitelist.insert(key).second;
		} else {
			changed = (s.streamerWhitelist.erase(key) > 0);
		}
		if (changed) {
			saveStreamerWhitelistLocked(s);
		}
	}
	if (changed) {
		publishEvent(kEventStreamerWhitelist);
		publishEvent(kEventChanged);
#if defined(SPARK_DESKTOP_BUILD)
		updateAllWindowsOnMain();
#endif // SPARK_DESKTOP_BUILD
	}
}

QVector<PeerId> streamerWhitelistedPeers(AccountId accountId) {
	ensureInitialized();
	QVector<PeerId> result;
	if (accountId == 0
		|| !gHasAnyStreamerWhitelist.load(std::memory_order_acquire)) {
		return result;
	}
	{
		auto &s = state();
		const std::lock_guard lock(s.mutex);
		for (const auto &key : s.streamerWhitelist) {
			if (key.accountId == accountId) {
				result.push_back(key.peerId);
			}
		}
	}
	std::sort(result.begin(), result.end());
	return result;
}

// ---- #19 Link X-Ray -------------------------------------------------------

bool linkXrayEnabled() {
	ensureInitialized();
	return gLinkXrayEnabled.load(std::memory_order_acquire);
}

void setLinkXrayEnabled(bool enabled) {
	ensureInitialized();
	gLinkXrayEnabled.store(enabled, std::memory_order_release);
	writeSettingValue(kKeyLinkXray, enabled, kEventLinkXray);
}

UrlSafetyReport inspectUrlSafety(
		const QString &targetUrl,
		const QString &visibleText) {
	UrlSafetyReport report;
	report.targetUrl = targetUrl;

	const auto trimmed = targetUrl.trimmed();
	if (trimmed.isEmpty()
		|| trimmed.startsWith(QStringLiteral("tg://"), Qt::CaseInsensitive)
		|| trimmed.startsWith(QStringLiteral("internal:"), Qt::CaseInsensitive)
		|| trimmed.startsWith(QStringLiteral("tonsite://"), Qt::CaseInsensitive)
		|| trimmed.startsWith(QStringLiteral("mailto:"), Qt::CaseInsensitive)) {
		return report;
	}

	const auto url = QUrl::fromUserInput(trimmed);
	if (!url.isValid()
		|| url.scheme().compare(QStringLiteral("tg"), Qt::CaseInsensitive) == 0
		|| url.scheme().compare(QStringLiteral("mailto"), Qt::CaseInsensitive) == 0) {
		return report;
	}

	const auto rawHost = url.host(QUrl::EncodeUnicode).trimmed();
	const auto prettyHost = url.host(QUrl::PrettyDecoded).trimmed();
	if (rawHost.isEmpty() && prettyHost.isEmpty()) {
		return report;
	}

	const auto aceBytes = QUrl::toAce(
		rawHost.isEmpty() ? prettyHost : rawHost,
		QUrl::AceTransitionalProcessing);
	const auto aceHost = QString::fromLatin1(aceBytes).toLower();
	const auto fromAceHost = QUrl::fromAce(
		aceBytes,
		QUrl::AceTransitionalProcessing);

	report.decodedHost = !fromAceHost.isEmpty()
		? fromAceHost.toLower()
		: (!prettyHost.isEmpty() ? prettyHost.toLower() : aceHost);

	QStringList reasons;

	if (!url.userInfo().isEmpty()) {
		report.hasEmbeddedCredentials = true;
		reasons.push_back(Spark::Tr(
			"Contains embedded credentials (user@host spoofing)",
			"Содержит встроенные учетные данные (подмена user@host)",
			"Enthält eingebettete Zugangsdaten (user@host-Täuschung)"));
	}

	if (isRawIpHostString(rawHost.isEmpty() ? report.decodedHost : rawHost)) {
		report.isRawIpHost = true;
		reasons.push_back(Spark::Tr(
			"Uses a raw IP address instead of a domain name",
			"Использует прямой IP-адрес вместо доменного имени",
			"Verwendet eine rohe IP-Adresse statt eines Domainnamens"));
	}

	const bool hasPunycode = aceHost.startsWith(QStringLiteral("xn--"))
		|| aceHost.contains(QStringLiteral(".xn--"));
	const bool mixed = hasMixedScripts(report.decodedHost)
		|| hasMixedScripts(prettyHost)
		|| hasMixedScripts(rawHost);
	if (hasPunycode || mixed) {
		report.isPunycodeOrHomograph = true;
		if (mixed) {
			reasons.push_back(Spark::Tr(
				"Mixed alphabet characters detected (possible IDN homograph attack)",
				"Обнаружено смешение алфавитов (возможная IDN-подмена символов)",
				"Gemischte Alphabete erkannt (möglicher IDN-Homograph-Angriff)"));
		} else {
			reasons.push_back(Spark::Tr(
				"Internationalized Punycode domain (xn--)",
				"Интернационализированный Punycode-домен (xn--)",
				"Internationalisierte Punycode-Domain (xn--)"));
		}
	}

	const auto visHost = extractVisibleHostCandidate(visibleText);
	if (!visHost.isEmpty()) {
		report.visibleHost = visHost;
		const auto targetCmp = report.decodedHost;
		const auto visAce = QString::fromLatin1(
			QUrl::toAce(visHost, QUrl::AceTransitionalProcessing)).toLower();
		const bool exactMatch = (targetCmp == visHost) || (aceHost == visAce);
		const bool isSubdomain = targetCmp.endsWith(QChar('.') + visHost)
			|| aceHost.endsWith(QChar('.') + visAce);
		if (!exactMatch && !isSubdomain) {
			report.isMismatchedVisibleHost = true;
			reasons.push_back(Spark::Tr(
				"Visible link text (%1) points to a different domain (%2)",
				"Видимый текст ссылки (%1) ведет на другой домен (%2)",
				"Sichtbarer Linktext (%1) verweist auf eine andere Domain (%2)")
				.arg(visHost, report.decodedHost));
		}
	}

	report.suspicious = report.isPunycodeOrHomograph
		|| report.isMismatchedVisibleHost
		|| report.hasEmbeddedCredentials
		|| report.isRawIpHost;
	report.reasonSummary = reasons.join(QStringLiteral("\n"));
	return report;
}

// ---- #20 Outgoing File Metadata Scrubber ----------------------------------

bool stripOutgoingMetadata() {
	ensureInitialized();
	return gStripOutgoingMetadata.load(std::memory_order_acquire);
}

void setStripOutgoingMetadata(bool enabled) {
	ensureInitialized();
	gStripOutgoingMetadata.store(enabled, std::memory_order_release);
	writeSettingValue(kKeyStripMetadata, enabled, kEventStripMetadata);
}

// ---- #21 Peer Identity Log ------------------------------------------------

bool peerIdentityLogEnabled() {
	ensureInitialized();
	return gPeerIdentityLogEnabled.load(std::memory_order_acquire);
}

void setPeerIdentityLogEnabled(bool enabled) {
	ensureInitialized();
	gPeerIdentityLogEnabled.store(enabled, std::memory_order_release);
	writeSettingValue(kKeyPeerIdentityLog, enabled, kEventPeerIdentityLog);
}

void recordPeerIdentityChange(
		AccountId accountId,
		PeerId peerId,
		const QString &field,
		const QString &oldValue,
		const QString &newValue) {
	ensureInitialized();
	if (accountId == 0
		|| peerId == 0
		|| SparkSettings::streamerMode()
		|| !gPeerIdentityLogEnabled.load(std::memory_order_acquire)) {
		return;
	}
	const auto oldTrimmed = oldValue.trimmed();
	const auto newTrimmed = newValue.trimmed();
	if (oldTrimmed.isEmpty() || oldTrimmed == newTrimmed) {
		return;
	}
	const auto nowSec = static_cast<qint64>(QDateTime::currentSecsSinceEpoch());
	auto &dbWrap = identityDb();
	const std::lock_guard lock(dbWrap.mutex);
	sqlite3 *db = dbWrap.ensureOpenLocked();
	if (!db) {
		return;
	}
	{
		IdentityStmt stmt(
			db,
			"INSERT INTO spark_peer_identity_log "
			"(account_id, peer_id, field, old_value, new_value, changed_at) "
			"VALUES (?1, ?2, ?3, ?4, ?5, ?6);");
		stmt.bindInt64(1, static_cast<qint64>(accountId));
		stmt.bindInt64(2, static_cast<qint64>(peerId));
		stmt.bindText(3, field);
		stmt.bindText(4, oldTrimmed);
		stmt.bindText(5, newTrimmed);
		stmt.bindInt64(6, nowSec);
		if (!stmt.exec()) {
			return;
		}
	}
	IdentityStmt prune(
		db,
		"DELETE FROM spark_peer_identity_log WHERE id NOT IN ("
		"SELECT id FROM spark_peer_identity_log ORDER BY id DESC LIMIT ?1);");
	prune.bindInt64(1, kMaxIdentityRows);
	prune.exec();
}

QVector<PeerIdentityEvent> peerIdentityHistory(
		AccountId accountId,
		PeerId peerId,
		int limit) {
	ensureInitialized();
	QVector<PeerIdentityEvent> result;
	if (accountId == 0 || peerId == 0 || limit <= 0) {
		return result;
	}
	const int clampedLimit = std::clamp(limit, 1, kMaxIdentityRows);
	auto &dbWrap = identityDb();
	const std::lock_guard lock(dbWrap.mutex);
	sqlite3 *db = dbWrap.ensureOpenLocked();
	if (!db) {
		return result;
	}
	IdentityStmt stmt(
		db,
		"SELECT id, account_id, peer_id, field, old_value, new_value, changed_at "
		"FROM spark_peer_identity_log "
		"WHERE account_id = ?1 AND peer_id = ?2 "
		"ORDER BY id DESC LIMIT ?3;");
	stmt.bindInt64(1, static_cast<qint64>(accountId));
	stmt.bindInt64(2, static_cast<qint64>(peerId));
	stmt.bindInt64(3, clampedLimit);
	while (stmt.row()) {
		PeerIdentityEvent ev;
		ev.id = stmt.colInt64(0);
		ev.accountId = static_cast<AccountId>(stmt.colInt64(1));
		ev.peerId = static_cast<PeerId>(stmt.colInt64(2));
		ev.field = stmt.colText(3);
		ev.oldValue = stmt.colText(4);
		ev.newValue = stmt.colText(5);
		ev.changedAtUnixSec = stmt.colInt64(6);
		result.push_back(std::move(ev));
	}
	return result;
}

// ---- #23 Colored Peer CRM Tags & Pinned Sticky Note Bar -------------------

bool showStickyNoteBarInChat() {
	ensureInitialized();
	return gShowStickyNoteBarInChat.load(std::memory_order_acquire);
}

void setShowStickyNoteBarInChat(bool enabled) {
	ensureInitialized();
	gShowStickyNoteBarInChat.store(enabled, std::memory_order_release);
	writeSettingValue(
		kKeyStickyBarInChat,
		enabled,
		kEventStickyBar,
		kEventStickyBarChanged);
}

PeerCrmTagInfo peerCrmTag(AccountId accountId, PeerId peerId) {
	ensureInitialized();
	if (accountId == 0 || peerId == 0) {
		return {};
	}
	auto &s = state();
	const std::lock_guard lock(s.mutex);
	const auto it = s.crmTags.find(PeerKey{ accountId, peerId });
	if (it == s.crmTags.end()) {
		return {};
	}
	return it->second;
}

void setPeerCrmTag(
		AccountId accountId,
		PeerId peerId,
		const QString &label,
		const QColor &color) {
	ensureInitialized();
	if (accountId == 0 || peerId == 0) {
		return;
	}
	const auto trimmed = label.trimmed();
	if (trimmed.isEmpty()) {
		clearPeerCrmTag(accountId, peerId);
		return;
	}
	{
		auto &s = state();
		const std::lock_guard lock(s.mutex);
		s.crmTags.insert_or_assign(
			PeerKey{ accountId, peerId },
			PeerCrmTagInfo{
				trimmed,
				color.isValid() ? color : QColor(0x33, 0x90, 0xEC),
			});
		saveCrmTagsLocked(s);
	}
	publishEvent(kEventStickyBarChanged);
	publishEvent(kEventChanged);
}

void clearPeerCrmTag(AccountId accountId, PeerId peerId) {
	ensureInitialized();
	if (accountId == 0 || peerId == 0) {
		return;
	}
	bool removed = false;
	{
		auto &s = state();
		const std::lock_guard lock(s.mutex);
		removed = (s.crmTags.erase(PeerKey{ accountId, peerId }) > 0);
		if (removed) {
			saveCrmTagsLocked(s);
		}
	}
	if (removed) {
		publishEvent(kEventStickyBarChanged);
		publishEvent(kEventChanged);
	}
}

QVector<PeerCrmTagRecord> listAllCrmTags(AccountId accountId) {
	ensureInitialized();
	QVector<PeerCrmTagRecord> result;
	{
		auto &s = state();
		const std::lock_guard lock(s.mutex);
		result.reserve(static_cast<qsizetype>(s.crmTags.size()));
		for (const auto &[key, info] : s.crmTags) {
			if (accountId == 0 || key.accountId == accountId) {
				result.push_back(PeerCrmTagRecord{
					key.accountId,
					key.peerId,
					info.label,
					info.color,
				});
			}
		}
	}
	std::sort(
		result.begin(),
		result.end(),
		[](const PeerCrmTagRecord &a, const PeerCrmTagRecord &b) {
			return (a.accountId != b.accountId)
				? (a.accountId < b.accountId)
				: (a.peerId < b.peerId);
		});
	return result;
}

// ---- #30 Account Persona Shield -------------------------------------------

bool personaShieldEnabled() {
	ensureInitialized();
	return gPersonaShieldEnabled.load(std::memory_order_acquire);
}

void setPersonaShieldEnabled(bool enabled) {
	ensureInitialized();
	gPersonaShieldEnabled.store(enabled, std::memory_order_release);
	writeSettingValue(kKeyPersonaShield, enabled, kEventPersonaShield);
}

bool confirmPublicGroupSend() {
	ensureInitialized();
	return gConfirmPublicGroupSend.load(std::memory_order_acquire);
}

void setConfirmPublicGroupSend(bool enabled) {
	ensureInitialized();
	gConfirmPublicGroupSend.store(enabled, std::memory_order_release);
	writeSettingValue(kKeyConfirmPublicGroup, enabled, kEventConfirmPublicGroup);
}

// ---- #32 Code Block Diff Clipboard Slot -----------------------------------

void setPinnedDiffCodeSnippet(const QString &code, const QString &sourceLabel) {
	ensureInitialized();
	{
		auto &s = state();
		const std::lock_guard lock(s.mutex);
		s.diffCodeSnippet = code;
		s.diffCodeLabel = sourceLabel;
	}
	publishEvent(kEventChanged);
}

QString pinnedDiffCodeSnippet() {
	ensureInitialized();
	auto &s = state();
	const std::lock_guard lock(s.mutex);
	return s.diffCodeSnippet;
}

QString pinnedDiffCodeLabel() {
	ensureInitialized();
	auto &s = state();
	const std::lock_guard lock(s.mutex);
	return s.diffCodeLabel;
}

// ---- #35 Local Authenticated Named-Pipe IPC -------------------------------

bool localIpcEnabled() {
	ensureInitialized();
	return gLocalIpcEnabled.load(std::memory_order_acquire);
}

void setLocalIpcEnabled(bool enabled) {
	ensureInitialized();
	gLocalIpcEnabled.store(enabled, std::memory_order_release);
	writeSettingValue(
		kKeyLocalIpcEnabled,
		enabled,
		kEventLocalIpc,
		kEventIpcChanged);
	syncLocalIpcServer();
}

QString localIpcPipeName() {
	return QStringLiteral("spark_desktop");
}

QString localIpcTokenFilePath() {
	return SparkSettings::appDataDir() + QStringLiteral("/ipc.token");
}

void syncLocalIpcServer() {
	ensureInitialized();
#if defined(SPARK_DESKTOP_BUILD)
	if (!QCoreApplication::instance()) {
		return;
	}
	if (isMainGuiThread()) {
		LocalIpcController::instance().sync();
	} else {
		crl::on_main([] {
			LocalIpcController::instance().sync();
		});
	}
#endif // SPARK_DESKTOP_BUILD
}

// ---- Quick HUD Strip, Drawer Quick Toggles & Peer Context Menu Pins -------

bool showQuickHudStrip() {
	ensureInitialized();
	return gShowQuickHudStrip.load(std::memory_order_acquire);
}

void setShowQuickHudStrip(bool enabled) {
	ensureInitialized();
	gShowQuickHudStrip.store(enabled, std::memory_order_release);
	writeSettingValue(kKeyQuickHud, enabled, kEventQuickHud);
}

bool showDrawerQuickToggles() {
	ensureInitialized();
	return gShowDrawerQuickToggles.load(std::memory_order_acquire);
}

void setShowDrawerQuickToggles(bool enabled) {
	ensureInitialized();
	gShowDrawerQuickToggles.store(enabled, std::memory_order_release);
	writeSettingValue(
		kKeyDrawerQuickToggles,
		enabled,
		kEventDrawerQuickToggles);
}

bool fullSidebarMode() {
	ensureInitialized();
	return gFullSidebarMode.load(std::memory_order_acquire);
}

void setFullSidebarMode(bool enabled) {
	ensureInitialized();
	gFullSidebarMode.store(enabled, std::memory_order_release);
	writeSettingValue(
		kKeyFullSidebarMode,
		enabled,
		kEventFullSidebarMode);
}

QStringList pinnedPeerMenuActions() {
	ensureInitialized();
	auto &s = state();
	const std::lock_guard lock(s.mutex);
	return s.pinnedPeerMenuActions;
}

void setPinnedPeerMenuActions(const QStringList &actionIds) {
	ensureInitialized();
	const auto normalized = normalizePeerMenuActions(actionIds);
	{
		auto &s = state();
		const std::lock_guard lock(s.mutex);
		s.pinnedPeerMenuActions = normalized;
		savePinnedPeerMenuActionsLocked(s);
	}
	publishEvent(kEventPeerMenuPins);
	publishEvent(kEventChanged);
}

bool isPeerMenuActionPinned(const QString &actionId) {
	ensureInitialized();
	const auto id = actionId.trimmed().toLower();
	if (id.isEmpty()) {
		return false;
	}
	auto &s = state();
	const std::lock_guard lock(s.mutex);
	return s.pinnedPeerMenuActions.contains(id);
}

// ---- Custom Hotkey Storage Foundation -------------------------------------

QString customHotkey(const QString &actionId, const QString &defaultSeq) {
	ensureInitialized();
	const auto key = actionId.trimmed();
	if (key.isEmpty()) {
		return defaultSeq;
	}
	auto &s = state();
	const std::lock_guard lock(s.mutex);
	const auto it = s.customHotkeys.constFind(key);
	return (it != s.customHotkeys.cend()) ? it.value() : defaultSeq;
}

void setCustomHotkey(const QString &actionId, const QString &seq) {
	ensureInitialized();
	const auto key = actionId.trimmed();
	if (key.isEmpty()) {
		return;
	}
	const auto trimmedSeq = seq.trimmed();
	{
		auto &s = state();
		const std::lock_guard lock(s.mutex);
		if (trimmedSeq.isEmpty()) {
			s.customHotkeys.remove(key);
		} else {
			s.customHotkeys.insert(key, trimmedSeq);
		}
		saveCustomHotkeysLocked(s);
	}
	publishEvent(kEventCustomHotkeys);
	publishEvent(kEventChanged);
}

void resetAllCustomHotkeys() {
	ensureInitialized();
	{
		auto &s = state();
		const std::lock_guard lock(s.mutex);
		s.customHotkeys.clear();
		saveCustomHotkeysLocked(s);
	}
	publishEvent(kEventCustomHotkeys);
	publishEvent(kEventChanged);
}

QVector<std::pair<QString, QString>> listCustomHotkeys() {
	ensureInitialized();
	QVector<std::pair<QString, QString>> result;
	auto &s = state();
	const std::lock_guard lock(s.mutex);
	result.reserve(s.customHotkeys.size());
	for (auto it = s.customHotkeys.cbegin(); it != s.customHotkeys.cend(); ++it) {
		result.push_back({ it.key(), it.value() });
	}
	return result;
}

// ---- Backup Serialization Helpers -----------------------------------------

QJsonObject exportBackupState(AccountId accountId) {
	ensureInitialized();
	QJsonObject out;
	out.insert(
		QStringLiteral("puntoShortcutEnabled"),
		gPuntoShortcutEnabled.load(std::memory_order_acquire));
	out.insert(
		QStringLiteral("textSnippetsEnabled"),
		gTextSnippetsEnabled.load(std::memory_order_acquire));
	out.insert(
		QStringLiteral("autoTrimVoiceSilence"),
		gAutoTrimVoiceSilence.load(std::memory_order_acquire));
	out.insert(
		QStringLiteral("voicePitchSemitones"),
		gVoicePitchSemitones.load(std::memory_order_acquire));
	out.insert(
		QStringLiteral("selectiveStreamerBlur"),
		gSelectiveStreamerBlur.load(std::memory_order_acquire));
	out.insert(
		QStringLiteral("autoDetectStreamingApps"),
		gAutoDetectStreamingApps.load(std::memory_order_acquire));
	out.insert(
		QStringLiteral("streamerBlurChatMedia"),
		gStreamerBlurChatMedia.load(std::memory_order_acquire));
	out.insert(
		QStringLiteral("linkXrayEnabled"),
		gLinkXrayEnabled.load(std::memory_order_acquire));
	out.insert(
		QStringLiteral("stripOutgoingMetadata"),
		gStripOutgoingMetadata.load(std::memory_order_acquire));
	out.insert(
		QStringLiteral("peerIdentityLogEnabled"),
		gPeerIdentityLogEnabled.load(std::memory_order_acquire));
	out.insert(
		QStringLiteral("showStickyNoteBarInChat"),
		gShowStickyNoteBarInChat.load(std::memory_order_acquire));
	out.insert(
		QStringLiteral("personaShieldEnabled"),
		gPersonaShieldEnabled.load(std::memory_order_acquire));
	out.insert(
		QStringLiteral("confirmPublicGroupSend"),
		gConfirmPublicGroupSend.load(std::memory_order_acquire));
	out.insert(
		QStringLiteral("localIpcEnabled"),
		gLocalIpcEnabled.load(std::memory_order_acquire));
	out.insert(
		QStringLiteral("showQuickHudStrip"),
		gShowQuickHudStrip.load(std::memory_order_acquire));
	out.insert(
		QStringLiteral("showDrawerQuickToggles"),
		gShowDrawerQuickToggles.load(std::memory_order_acquire));
	out.insert(
		QStringLiteral("hideSnoozedInChatList"),
		gHideSnoozedInChatList.load(std::memory_order_acquire));

	QJsonArray pinsArr;
	QJsonArray snippetsArr;
	QJsonArray crmTagsArr;
	QJsonArray snoozesArr;
	QJsonArray whitelistArr;
	QJsonObject hotkeysObj;

	{
		auto &s = state();
		const std::lock_guard lock(s.mutex);

		for (const auto &actionId : s.pinnedPeerMenuActions) {
			pinsArr.append(actionId);
		}

		for (const auto &sn : s.snippets) {
			QJsonObject item;
			item.insert(QStringLiteral("trigger"), sn.trigger);
			item.insert(QStringLiteral("body"), sn.body);
			snippetsArr.append(item);
		}

		QVector<PeerCrmTagRecord> tags;
		tags.reserve(static_cast<qsizetype>(s.crmTags.size()));
		for (const auto &[key, info] : s.crmTags) {
			if (accountId == 0 || key.accountId == accountId) {
				tags.push_back(PeerCrmTagRecord{
					key.accountId,
					key.peerId,
					info.label,
					info.color,
				});
			}
		}
		std::sort(
			tags.begin(),
			tags.end(),
			[](const PeerCrmTagRecord &a, const PeerCrmTagRecord &b) {
				return (a.accountId != b.accountId)
					? (a.accountId < b.accountId)
					: (a.peerId < b.peerId);
			});
		for (const auto &rec : tags) {
			QJsonObject item;
			item.insert(
				QStringLiteral("accountId"),
				static_cast<qint64>(rec.accountId));
			item.insert(
				QStringLiteral("peerId"),
				static_cast<qint64>(rec.peerId));
			item.insert(QStringLiteral("label"), rec.label);
			item.insert(
				QStringLiteral("color"),
				rec.color.isValid()
					? rec.color.name(QColor::HexArgb)
					: QStringLiteral("#ff3390ec"));
			crmTagsArr.append(item);
		}

		for (const auto &entry : s.snoozes) {
			if (accountId != 0 && entry.accountId != accountId) {
				continue;
			}
			QJsonObject item;
			item.insert(
				QStringLiteral("accountId"),
				static_cast<qint64>(entry.accountId));
			item.insert(
				QStringLiteral("peerId"),
				static_cast<qint64>(entry.peerId));
			item.insert(QStringLiteral("wakeAtUnixMs"), entry.wakeAtUnixMs);
			item.insert(QStringLiteral("peerTitle"), entry.peerTitle);
			snoozesArr.append(item);
		}

		QVector<PeerKey> wlSorted;
		wlSorted.reserve(static_cast<qsizetype>(s.streamerWhitelist.size()));
		for (const auto &key : s.streamerWhitelist) {
			if (accountId == 0 || key.accountId == accountId) {
				wlSorted.push_back(key);
			}
		}
		std::sort(
			wlSorted.begin(),
			wlSorted.end(),
			[](const PeerKey &a, const PeerKey &b) {
				return (a.accountId != b.accountId)
					? (a.accountId < b.accountId)
					: (a.peerId < b.peerId);
			});
		for (const auto &key : wlSorted) {
			QJsonObject item;
			item.insert(
				QStringLiteral("accountId"),
				static_cast<qint64>(key.accountId));
			item.insert(
				QStringLiteral("peerId"),
				static_cast<qint64>(key.peerId));
			whitelistArr.append(item);
		}

		for (auto it = s.customHotkeys.cbegin();
				it != s.customHotkeys.cend();
				++it) {
			hotkeysObj.insert(it.key(), it.value());
		}
	}

	out.insert(QStringLiteral("pinnedPeerMenuActions"), pinsArr);
	out.insert(QStringLiteral("snippets"), snippetsArr);
	out.insert(QStringLiteral("crmTags"), crmTagsArr);
	out.insert(QStringLiteral("snoozedChats"), snoozesArr);
	out.insert(QStringLiteral("streamerWhitelist"), whitelistArr);
	out.insert(QStringLiteral("customHotkeys"), hotkeysObj);
	return out;
}

int importBackupState(const QJsonObject &obj, AccountId accountId) {
	ensureInitialized();
	int imported = 0;
	QVector<const char *> eventsToPublish;
	const auto queueEvent = [&](const char *ev) {
		if (!ev || std::string_view(ev) == std::string_view(kEventChanged)) {
			return;
		}
		for (const auto *existing : eventsToPublish) {
			if (std::string_view(existing) == std::string_view(ev)) {
				return;
			}
		}
		eventsToPublish.push_back(ev);
	};

	const auto resolveAccount = [accountId](const QJsonObject &item) -> AccountId {
		if (accountId != 0) {
			return accountId;
		}
		return static_cast<AccountId>(
			item.value(QStringLiteral("accountId")).toInteger(0));
	};

	bool ipcChanged = false;
	bool autoDetectTurnedOn = false;
	bool visualChanged = false;

	{
		auto &s = state();
		const std::lock_guard lock(s.mutex);

		const auto importBool = [&](
				const QString &jsonKey,
				std::atomic<bool> &atom,
				const char *storeKey,
				const char *eventKey,
				const char *extraEventKey = nullptr) -> bool {
			if (const auto val = obj.value(jsonKey); val.isBool()) {
				const bool b = val.toBool();
				atom.store(b, std::memory_order_release);
				s.store.setValue(QString::fromUtf8(storeKey), b);
				queueEvent(eventKey);
				queueEvent(extraEventKey);
				++imported;
				return true;
			}
			return false;
		};

		importBool(
			QStringLiteral("puntoShortcutEnabled"),
			gPuntoShortcutEnabled,
			kKeyPuntoShortcut,
			kEventPunto);
		importBool(
			QStringLiteral("textSnippetsEnabled"),
			gTextSnippetsEnabled,
			kKeyTextSnippets,
			kEventSnippets);
		importBool(
			QStringLiteral("autoTrimVoiceSilence"),
			gAutoTrimVoiceSilence,
			kKeyAutoTrimVoice,
			kEventAutoTrimVoice);
		if (const auto val = obj.value(QStringLiteral("voicePitchSemitones"));
				val.isDouble()) {
			const int clamped = std::clamp(val.toInt(), -6, 6);
			gVoicePitchSemitones.store(clamped, std::memory_order_release);
			s.store.setValue(QString::fromUtf8(kKeyVoicePitch), clamped);
			queueEvent(kEventVoicePitch);
			++imported;
		}
		if (importBool(
				QStringLiteral("selectiveStreamerBlur"),
				gSelectiveStreamerBlur,
				kKeySelectiveBlur,
				kEventSelectiveBlur)) {
			visualChanged = true;
		}
		if (importBool(
				QStringLiteral("autoDetectStreamingApps"),
				gAutoDetectStreamingApps,
				kKeyAutoDetectStream,
				kEventAutoDetectStream)) {
			visualChanged = true;
			if (gAutoDetectStreamingApps.load(std::memory_order_acquire)) {
				autoDetectTurnedOn = true;
			}
		}
		if (importBool(
				QStringLiteral("streamerBlurChatMedia"),
				gStreamerBlurChatMedia,
				kKeyStreamerBlurChatMedia,
				kEventStreamerBlurChatMedia)) {
			visualChanged = true;
		}
		importBool(
			QStringLiteral("linkXrayEnabled"),
			gLinkXrayEnabled,
			kKeyLinkXray,
			kEventLinkXray);
		importBool(
			QStringLiteral("stripOutgoingMetadata"),
			gStripOutgoingMetadata,
			kKeyStripMetadata,
			kEventStripMetadata);
		importBool(
			QStringLiteral("peerIdentityLogEnabled"),
			gPeerIdentityLogEnabled,
			kKeyPeerIdentityLog,
			kEventPeerIdentityLog);
		importBool(
			QStringLiteral("showStickyNoteBarInChat"),
			gShowStickyNoteBarInChat,
			kKeyStickyBarInChat,
			kEventStickyBar,
			kEventStickyBarChanged);
		importBool(
			QStringLiteral("personaShieldEnabled"),
			gPersonaShieldEnabled,
			kKeyPersonaShield,
			kEventPersonaShield);
		importBool(
			QStringLiteral("confirmPublicGroupSend"),
			gConfirmPublicGroupSend,
			kKeyConfirmPublicGroup,
			kEventConfirmPublicGroup);
		if (importBool(
				QStringLiteral("localIpcEnabled"),
				gLocalIpcEnabled,
				kKeyLocalIpcEnabled,
				kEventLocalIpc,
				kEventIpcChanged)) {
			ipcChanged = true;
		}
		importBool(
			QStringLiteral("showQuickHudStrip"),
			gShowQuickHudStrip,
			kKeyQuickHud,
			kEventQuickHud);
		importBool(
			QStringLiteral("showDrawerQuickToggles"),
			gShowDrawerQuickToggles,
			kKeyDrawerQuickToggles,
			kEventDrawerQuickToggles);
		if (importBool(
				QStringLiteral("hideSnoozedInChatList"),
				gHideSnoozedInChatList,
				kKeySnoozeHideInList,
				kEventSnoozeHideInList)) {
			visualChanged = true;
		}

		if (const auto val = obj.value(QStringLiteral("pinnedPeerMenuActions"));
				val.isArray()) {
			QStringList rawPins;
			for (const auto &entry : val.toArray()) {
				if (entry.isString()) {
					rawPins.push_back(entry.toString());
				}
			}
			s.pinnedPeerMenuActions = normalizePeerMenuActions(rawPins);
			savePinnedPeerMenuActionsLocked(s);
			queueEvent(kEventPeerMenuPins);
			++imported;
		}

		if (const auto val = obj.value(QStringLiteral("snippets"));
				val.isArray()) {
			bool anySnippets = false;
			for (const auto &entry : val.toArray()) {
				if (!entry.isObject()) {
					continue;
				}
				const auto item = entry.toObject();
				const auto trig = normalizeTrigger(
					item.value(QStringLiteral("trigger")).toString());
				if (trig.isEmpty()) {
					continue;
				}
				const auto body = item.value(QStringLiteral("body")).toString();
				bool found = false;
				for (auto &sn : s.snippets) {
					if (sn.trigger.compare(trig, Qt::CaseInsensitive) == 0) {
						sn.trigger = trig;
						sn.body = body;
						found = true;
						break;
					}
				}
				if (!found) {
					s.snippets.push_back(TextSnippet{ trig, body });
				}
				anySnippets = true;
				++imported;
			}
			if (anySnippets) {
				saveSnippetsLocked(s);
				queueEvent(kEventSnippets);
			}
		}

		if (const auto val = obj.value(QStringLiteral("crmTags"));
				val.isArray()) {
			bool anyTags = false;
			for (const auto &entry : val.toArray()) {
				if (!entry.isObject()) {
					continue;
				}
				const auto item = entry.toObject();
				const auto acct = resolveAccount(item);
				const auto peerId = static_cast<PeerId>(
					item.value(QStringLiteral("peerId")).toInteger(0));
				const auto label = item.value(QStringLiteral("label"))
					.toString()
					.trimmed();
				const auto color = QColor(
					item.value(QStringLiteral("color")).toString());
				if (acct != 0 && peerId != 0 && !label.isEmpty()) {
					s.crmTags.insert_or_assign(
						PeerKey{ acct, peerId },
						PeerCrmTagInfo{
							label,
							color.isValid() ? color : QColor(0x33, 0x90, 0xEC),
						});
					anyTags = true;
					++imported;
				}
			}
			if (anyTags) {
				saveCrmTagsLocked(s);
				queueEvent(kEventStickyBarChanged);
			}
		}

		if (const auto val = obj.value(QStringLiteral("snoozedChats"));
				val.isArray()) {
			bool anySnoozes = false;
			for (const auto &entry : val.toArray()) {
				if (!entry.isObject()) {
					continue;
				}
				const auto item = entry.toObject();
				const auto acct = resolveAccount(item);
				const auto peerId = static_cast<PeerId>(
					item.value(QStringLiteral("peerId")).toInteger(0));
				const auto wakeAt = static_cast<qint64>(
					item.value(QStringLiteral("wakeAtUnixMs")).toInteger(0));
				const auto title = item.value(QStringLiteral("peerTitle")).toString();
				if (acct == 0 || peerId == 0 || wakeAt <= 0) {
					continue;
				}
				bool updated = false;
				for (auto &existing : s.snoozes) {
					if (existing.accountId == acct && existing.peerId == peerId) {
						existing.wakeAtUnixMs = wakeAt;
						if (!title.isEmpty()) {
							existing.peerTitle = title;
						}
						updated = true;
						break;
					}
				}
				if (!updated) {
					s.snoozes.push_back(SnoozedChatEntry{
						acct,
						peerId,
						wakeAt,
						title,
					});
				}
				anySnoozes = true;
				++imported;
			}
			if (anySnoozes) {
				std::sort(
					s.snoozes.begin(),
					s.snoozes.end(),
					[](const SnoozedChatEntry &a, const SnoozedChatEntry &b) {
						return a.wakeAtUnixMs < b.wakeAtUnixMs;
					});
				saveSnoozesLocked(s);
			}
		}

		if (const auto val = obj.value(QStringLiteral("streamerWhitelist"));
				val.isArray()) {
			bool anyWl = false;
			for (const auto &entry : val.toArray()) {
				AccountId acct = 0;
				PeerId peerId = 0;
				if (entry.isObject()) {
					const auto item = entry.toObject();
					acct = resolveAccount(item);
					peerId = static_cast<PeerId>(
						item.value(QStringLiteral("peerId")).toInteger(0));
				} else if (entry.isDouble() && accountId != 0) {
					acct = accountId;
					peerId = static_cast<PeerId>(entry.toInteger(0));
				}
				if (acct != 0 && peerId != 0) {
					s.streamerWhitelist.insert(PeerKey{ acct, peerId });
					anyWl = true;
					++imported;
				}
			}
			if (anyWl) {
				saveStreamerWhitelistLocked(s);
				queueEvent(kEventStreamerWhitelist);
				visualChanged = true;
			}
		}

		if (const auto val = obj.value(QStringLiteral("customHotkeys"));
				val.isObject()) {
			bool anyHk = false;
			const auto hkObj = val.toObject();
			for (auto it = hkObj.constBegin(); it != hkObj.constEnd(); ++it) {
				const auto id = it.key().trimmed();
				if (id.isEmpty() || !it.value().isString()) {
					continue;
				}
				const auto seq = it.value().toString().trimmed();
				if (seq.isEmpty()) {
					continue;
				}
				s.customHotkeys.insert(id, seq);
				anyHk = true;
				++imported;
			}
			if (anyHk) {
				saveCustomHotkeysLocked(s);
				queueEvent(kEventCustomHotkeys);
			}
		}

		if (imported > 0) {
			s.store.sync();
		}
	}

	for (const auto *ev : eventsToPublish) {
		publishEvent(ev);
	}
	if (imported > 0) {
		publishEvent(kEventChanged);
	}
	if (ipcChanged) {
		syncLocalIpcServer();
	}
	if (autoDetectTurnedOn) {
		gLastProcessPollMs.store(0, std::memory_order_release);
		pollStreamingProcessesAsync();
	}
#if defined(SPARK_DESKTOP_BUILD)
	if (visualChanged) {
		updateAllWindowsOnMain();
	}
#endif // SPARK_DESKTOP_BUILD

	return imported;
}

} // namespace Spark::NextGen
