#pragma once

#include "spark/spark_types.h"

#include <QColor>
#include <QString>
#include <QStringList>
#include <QVector>

namespace Spark::NextGen {

struct SnoozedChatEntry {
	AccountId accountId = 0;
	PeerId peerId = 0;
	qint64 wakeAtUnixMs = 0;
	QString peerTitle;
};

struct TextSnippet {
	QString trigger; // e.g. ";addr" or ";sig"
	QString body;    // supports {peer_name}, {my_name}, {date}, {time}, {clipboard}
};

struct UrlSafetyReport {
	bool suspicious = false;
	bool isPunycodeOrHomograph = false;
	bool isMismatchedVisibleHost = false;
	bool hasEmbeddedCredentials = false;
	bool isRawIpHost = false;
	QString targetUrl;
	QString decodedHost;
	QString visibleHost;
	QString reasonSummary;
};

struct PeerIdentityEvent {
	qint64 id = 0;
	AccountId accountId = 0;
	PeerId peerId = 0;
	QString field; // "name" or "username"
	QString oldValue;
	QString newValue;
	qint64 changedAtUnixSec = 0;
};

struct PeerCrmTagInfo {
	QString label;
	QColor color;
};

void ensureInitialized();

// #4 Inbox Triage / Snooze Chat
void snoozeChat(
	AccountId accountId,
	PeerId peerId,
	qint64 wakeAtUnixMs,
	const QString &peerTitle = QString());
void unsnoozeChat(AccountId accountId, PeerId peerId);
[[nodiscard]] bool isChatSnoozed(AccountId accountId, PeerId peerId);
[[nodiscard]] qint64 chatSnoozedUntil(AccountId accountId, PeerId peerId);
[[nodiscard]] QVector<SnoozedChatEntry> listSnoozedChats(AccountId accountId = 0);
[[nodiscard]] QVector<SnoozedChatEntry> popDueSnoozedChats(qint64 nowUnixMs);

// #5 Punto RU<->EN Keyboard Layout Switcher & Smart Snippets
[[nodiscard]] bool puntoShortcutEnabled();
void setPuntoShortcutEnabled(bool enabled);
[[nodiscard]] QString flipRuEnKeyboardLayout(const QString &text);

[[nodiscard]] bool textSnippetsEnabled();
void setTextSnippetsEnabled(bool enabled);
[[nodiscard]] QVector<TextSnippet> listTextSnippets();
void upsertTextSnippet(const QString &trigger, const QString &body);
void removeTextSnippet(const QString &trigger);
[[nodiscard]] QString tryExpandTrailingSnippet(
	const QString &fullText,
	const QString &peerName,
	const QString &myName,
	bool *expandedOut = nullptr);

// #14 Microphone / Outgoing Voice Post-Processing
[[nodiscard]] bool autoTrimVoiceSilence();
void setAutoTrimVoiceSilence(bool enabled);
[[nodiscard]] int voicePitchSemitones(); // -6 .. +6, 0 = normal
void setVoicePitchSemitones(int semitones);

// #17 Selective Smart Streamer Blur & Auto-OBS/Streaming Software Detection
[[nodiscard]] bool selectiveStreamerBlur();
void setSelectiveStreamerBlur(bool enabled);
[[nodiscard]] bool autoDetectStreamingApps();
void setAutoDetectStreamingApps(bool enabled);
[[nodiscard]] bool isStreamingAppDetectedNow();
[[nodiscard]] bool shouldBlurSidebarNow();
void pollStreamingProcessesAsync();

// #19 Link X-Ray (IDN Homograph / Punycode / Spoofed Domain Shield)
[[nodiscard]] bool linkXrayEnabled();
void setLinkXrayEnabled(bool enabled);
[[nodiscard]] UrlSafetyReport inspectUrlSafety(
	const QString &targetUrl,
	const QString &visibleText = QString());

// #20 Outgoing File Metadata Scrubber (EXIF / GPS / XMP)
[[nodiscard]] bool stripOutgoingMetadata();
void setStripOutgoingMetadata(bool enabled);

// #21 Peer Identity & @username / Name Change History
[[nodiscard]] bool peerIdentityLogEnabled();
void setPeerIdentityLogEnabled(bool enabled);
void recordPeerIdentityChange(
	AccountId accountId,
	PeerId peerId,
	const QString &field,
	const QString &oldValue,
	const QString &newValue);
[[nodiscard]] QVector<PeerIdentityEvent> peerIdentityHistory(
	AccountId accountId,
	PeerId peerId,
	int limit = 100);

// #23 Colored Peer CRM Tags & Pinned Sticky Note Bar
[[nodiscard]] bool showStickyNoteBarInChat();
void setShowStickyNoteBarInChat(bool enabled);
[[nodiscard]] PeerCrmTagInfo peerCrmTag(AccountId accountId, PeerId peerId);
void setPeerCrmTag(
	AccountId accountId,
	PeerId peerId,
	const QString &label,
	const QColor &color);
void clearPeerCrmTag(AccountId accountId, PeerId peerId);

// #30 Account Persona Shield
[[nodiscard]] bool personaShieldEnabled();
void setPersonaShieldEnabled(bool enabled);
[[nodiscard]] bool confirmPublicGroupSend();
void setConfirmPublicGroupSend(bool enabled);

// #32 Code Block Diff Clipboard Slot
void setPinnedDiffCodeSnippet(const QString &code, const QString &sourceLabel);
[[nodiscard]] QString pinnedDiffCodeSnippet();
[[nodiscard]] QString pinnedDiffCodeLabel();

// #35 Local Authenticated Named-Pipe IPC (\\.\pipe\spark_desktop)
[[nodiscard]] bool localIpcEnabled();
void setLocalIpcEnabled(bool enabled);
[[nodiscard]] QString localIpcPipeName();
[[nodiscard]] QString localIpcTokenFilePath();
void syncLocalIpcServer();

} // namespace Spark::NextGen
