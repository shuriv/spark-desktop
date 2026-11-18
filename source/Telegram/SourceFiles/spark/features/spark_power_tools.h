// Spark Desktop - Power Tools, Local Productivity, Filters & Backup Facade.
// Pure QtCore + SQLite + SparkSettings (no tdesktop GUI dependencies).
#pragma once

#include "spark/spark_types.h"

#include <QtCore/QByteArray>
#include <QtCore/QString>

#include <rpl/producer.h>

#include <cstdint>
#include <tuple>
#include <vector>

namespace Spark {

enum class DoubleClickAction : int {
	UpstreamDefault = 0,
	Reply = 1,
	QuickReact = 2,
	EditOrReply = 3,
	CopyText = 4,
	RepeatMessage = 5,
	TranslateAi = 6,
	BookmarkLocally = 7,
	Disabled = 8,
};

enum class PersistentActivityMode : int {
	Off = 0,
	Typing = 1,
	RecordingVoice = 2,
	UploadingDocument = 3,
	PlayingGame = 4,
};

struct ShadowbanEntry {
	AccountId accountId = 0;
	PeerId peerId = 0;
	QString label;
	std::int64_t createdAt = 0;
};

struct SpamFilterRule {
	std::int64_t id = 0;
	QString pattern;
	bool isRegex = false;
	bool enabled = true;
};

struct BookmarkEntry {
	std::int64_t id = 0;
	AccountId accountId = 0;
	PeerId peerId = 0;
	MsgId msgId = 0;
	QString senderName;
	QString peerName;
	QString textPreview;
	std::int64_t msgDate = 0;
	std::int64_t createdAt = 0;
};

struct ReminderEntry {
	std::int64_t id = 0;
	AccountId accountId = 0;
	PeerId peerId = 0;
	MsgId msgId = 0;
	QString peerName;
	QString previewText;
	std::int64_t remindAt = 0;
	bool fired = false;
};

struct MathEvalResult {
	bool ok = false;
	double value = 0.0;
	QString formatted;
	QString error;
};

class PowerTools final {
public:
	static constexpr int kExpandedMaxAccounts = 24;

	// Warm up in-memory caches from SQLite once Database is open.
	static void ensureLoaded();
	static void reloadFromDatabase();

	// ---- Settings toggles & selectors -------------------------------------
	[[nodiscard]] static bool localPremiumBadge();
	static void setLocalPremiumBadge(bool value);

	[[nodiscard]] static bool topCenterNotifications();
	static void setTopCenterNotifications(bool value);

	[[nodiscard]] static bool hideDrawerMyProfile();
	static void setHideDrawerMyProfile(bool value);
	[[nodiscard]] static bool hideDrawerNewGroup();
	static void setHideDrawerNewGroup(bool value);
	[[nodiscard]] static bool hideDrawerNewChannel();
	static void setHideDrawerNewChannel(bool value);
	[[nodiscard]] static bool hideDrawerContacts();
	static void setHideDrawerContacts(bool value);
	[[nodiscard]] static bool hideDrawerCalls();
	static void setHideDrawerCalls(bool value);
	[[nodiscard]] static bool hideDrawerSavedMessages();
	static void setHideDrawerSavedMessages(bool value);
	[[nodiscard]] static bool hideDrawerNightMode();
	static void setHideDrawerNightMode(bool value);

	[[nodiscard]] static bool allowLocalCopyInProtectedChats();
	static void setAllowLocalCopyInProtectedChats(bool value);

	[[nodiscard]] static bool expandedAccountLimit();
	static void setExpandedAccountLimit(bool value);

	[[nodiscard]] static DoubleClickAction doubleClickAction();
	static void setDoubleClickAction(DoubleClickAction value);

	[[nodiscard]] static bool shadowbanEnabled();
	static void setShadowbanEnabled(bool value);

	[[nodiscard]] static bool spamFilterEnabled();
	static void setSpamFilterEnabled(bool value);

	// ---- Local Shadowban & Regex/Keyword Spam Filters (#20, #28) ----------
	[[nodiscard]] static bool isPeerShadowbanned(
		AccountId accountId,
		PeerId peerId);
	static void setPeerShadowbanned(
		AccountId accountId,
		PeerId peerId,
		bool banned,
		const QString &label = {});
	[[nodiscard]] static std::vector<ShadowbanEntry> shadowbannedPeers(
		AccountId accountId);

	[[nodiscard]] static bool matchesSpamFilter(const QString &text);
	[[nodiscard]] static std::vector<SpamFilterRule> spamFilters();
	[[nodiscard]] static bool addSpamFilter(
		const QString &pattern,
		bool isRegex,
		QString *errorOut = nullptr);
	static void removeSpamFilter(std::int64_t id);
	static void setSpamFilterRuleEnabled(std::int64_t id, bool enabled);

	[[nodiscard]] static rpl::producer<> filterRulesChanged();
	static void notifyFilterRulesChanged();

	// ---- Private Local Message Bookmarks (#47) ----------------------------
	[[nodiscard]] static bool isBookmarked(
		AccountId accountId,
		PeerId peerId,
		MsgId msgId);
	[[nodiscard]] static bool toggleBookmark(const BookmarkEntry &entry);
	static void removeBookmark(
		AccountId accountId,
		PeerId peerId,
		MsgId msgId);
	[[nodiscard]] static std::vector<BookmarkEntry> bookmarks(
		AccountId accountId,
		const QString &query = {});
	[[nodiscard]] static rpl::producer<> bookmarksChanged();

	// ---- Private Per-Chat Sticky Notes (#44) ------------------------------
	[[nodiscard]] static bool hasPeerNote(AccountId accountId, PeerId peerId);
	[[nodiscard]] static QString peerNote(AccountId accountId, PeerId peerId);
	static void setPeerNote(
		AccountId accountId,
		PeerId peerId,
		const QString &note);

	// ---- Local Remind-Me Message Timers (#41) -----------------------------
	[[nodiscard]] static std::int64_t addReminder(const ReminderEntry &entry);
	[[nodiscard]] static bool hasDueReminders(std::int64_t nowUnix);
	[[nodiscard]] static std::vector<ReminderEntry> popDueReminders(
		std::int64_t nowUnix);
	[[nodiscard]] static std::vector<ReminderEntry> pendingReminders(
		AccountId accountId);
	static void removeReminder(std::int64_t id);

	// ---- Persistent Outbound Activity (#36, runtime-only opt-in) ----------
	[[nodiscard]] static PersistentActivityMode persistentActivity(
		AccountId accountId,
		PeerId peerId);
	[[nodiscard]] static std::vector<
		std::tuple<AccountId, PeerId, PersistentActivityMode>
	> activePersistentActivities();
	static void setPersistentActivity(
		AccountId accountId,
		PeerId peerId,
		PersistentActivityMode mode);
	static void clearPersistentActivitiesForAccount(AccountId accountId);

	// ---- Inline Math & Expression Evaluator (#37) -------------------------
	[[nodiscard]] static MathEvalResult evaluateMathExpression(
		const QString &expression);

	// ---- Single-File Backup & Restore (#27) -------------------------------
	[[nodiscard]] static QByteArray exportBackupJson(AccountId accountId);
	[[nodiscard]] static bool importBackupJson(
		const QByteArray &jsonBytes,
		AccountId accountId,
		QString *summaryOrError = nullptr);
};

} // namespace Spark
