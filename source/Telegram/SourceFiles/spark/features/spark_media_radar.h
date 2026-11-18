// Spark Desktop - Batch 3 Media, Mention/Keyword Radar, Local Favorites & Tuning.
// Pure QtCore + SQLite + SparkSettings (no tdesktop GUI headers).
#pragma once

#include "spark/spark_types.h"

#include <QtCore/QByteArray>
#include <QtCore/QString>

#include <rpl/producer.h>

#include <cstdint>
#include <optional>
#include <vector>

namespace Spark {

enum class WindowBackdropMaterial : int {
	Default = 0,
	Mica = 1,
	Acrylic = 2,
	MicaAlt = 3,
};

enum class LocalFavoriteKind : int {
	Sticker = 0,
	Gif = 1,
};

enum class DownloadSpeedPreset : int {
	Standard = 0, // 8 sessions, start 1
	Fast = 1,     // 12 sessions, start 2
	Turbo = 2,    // 16 sessions, start 4 (max protocol media DCs)
};

struct LocalFavoriteEntry {
	AccountId accountId = 0;
	LocalFavoriteKind kind = LocalFavoriteKind::Sticker;
	std::uint64_t documentId = 0;
	QByteArray serializedDocument;
	std::int64_t addedAt = 0;
};

struct RadarRule {
	std::int64_t id = 0;
	QString pattern;
	bool isRegex = false;
	bool enabled = true;
};

struct RadarHit {
	std::int64_t id = 0;
	AccountId accountId = 0;
	PeerId peerId = 0;
	MsgId msgId = 0;
	QString peerName;
	QString senderName;
	QString matchedRule;
	QString messageText;
	std::int64_t msgDate = 0;
};

class MediaRadar final {
public:
	static void ensureLoaded();
	static void reloadFromDatabase();

	// ---- #9 Appearance Material & Custom Monospace Font -------------------
	[[nodiscard]] static WindowBackdropMaterial windowBackdropMaterial();
	static void setWindowBackdropMaterial(WindowBackdropMaterial value);

	[[nodiscard]] static QString customMonoFontFamily();
	static void setCustomMonoFontFamily(const QString &family);

	// ---- #43 Parallel Chunk Download Concurrency --------------------------
	[[nodiscard]] static DownloadSpeedPreset downloadSpeedPreset();
	static void setDownloadSpeedPreset(DownloadSpeedPreset value);
	[[nodiscard]] static int maxDownloadSessions();
	[[nodiscard]] static int startDownloadSessions();
	[[nodiscard]] static int startWaitedParts();

	// ---- #30 Extra Local Favorite Stickers & GIFs -------------------------
	[[nodiscard]] static bool isLocalFavorite(
		AccountId accountId,
		LocalFavoriteKind kind,
		std::uint64_t documentId);
	static void addLocalFavorite(
		AccountId accountId,
		LocalFavoriteKind kind,
		std::uint64_t documentId,
		const QByteArray &serializedDocument);
	static void removeLocalFavorite(
		AccountId accountId,
		LocalFavoriteKind kind,
		std::uint64_t documentId);
	[[nodiscard]] static std::vector<LocalFavoriteEntry> localFavorites(
		AccountId accountId,
		LocalFavoriteKind kind);
	[[nodiscard]] static rpl::producer<> localFavoritesChanged();

	// ---- #34 Mention & Keyword Radar Unified Feed -------------------------
	[[nodiscard]] static bool radarEnabled();
	static void setRadarEnabled(bool value);

	[[nodiscard]] static bool radarTrackMentions();
	static void setRadarTrackMentions(bool value);

	[[nodiscard]] static bool radarToastEnabled();
	static void setRadarToastEnabled(bool value);

	[[nodiscard]] static std::vector<RadarRule> radarRules();
	[[nodiscard]] static bool addRadarRule(
		const QString &pattern,
		bool isRegex,
		QString *errorOut = nullptr);
	static void removeRadarRule(std::int64_t id);
	static void setRadarRuleEnabled(std::int64_t id, bool enabled);

	[[nodiscard]] static std::optional<RadarHit> checkAndRecordIncoming(
		AccountId accountId,
		PeerId peerId,
		MsgId msgId,
		const QString &peerName,
		const QString &senderName,
		const QString &text,
		bool mentionsMe,
		std::int64_t msgDate);

	[[nodiscard]] static std::vector<RadarHit> radarHits(
		AccountId accountId,
		const QString &searchQuery = {},
		int limit = 200);
	static void clearRadarHits(AccountId accountId);
	[[nodiscard]] static rpl::producer<RadarHit> radarHitRecorded();
	[[nodiscard]] static rpl::producer<> radarChanged();
};

} // namespace Spark
