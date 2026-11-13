// Spark Desktop - shared value types.
// This file is intentionally free of any MTProto/TL-schema dependency.
// Spark metadata NEVER travels on the wire; it lives only in spark_storage.db
// and in the runtime fields mirrored on HistoryItem by the upstream hooks.
#pragma once

#include <QtCore/QByteArray>
#include <QtCore/QString>
#include <QtCore/QStringList>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <utility>
#include <vector>

namespace Spark {

using AccountId = std::int64_t;
using PeerId = std::int64_t;
using MsgId = std::int64_t;
using TopicRootId = std::int64_t;
using SenderId = std::int64_t;
using StoryId = std::int32_t;
using TimeId = std::int64_t;
using RowId = std::int64_t;

inline constexpr TopicRootId kNoTopic = 0;
inline constexpr MsgId kNoMsgId = 0;
inline constexpr std::size_t kEmbeddingDimensions = 384;
inline constexpr std::size_t kMaxSnapshotsPerPeer = 512;
inline constexpr std::size_t kMaxSnapshotBytes = 32ULL * 1024ULL * 1024ULL;
inline constexpr int kRrfK = 60;

// Lightweight, heap-friendly copy of everything we need to reconstruct a
// deleted HistoryItem. This is the ONLY payload copied into the L1 ring buffer
// on message receive; receiving a message performs zero SQLite writes.
struct MessageSnapshot {
	AccountId accountId = 0;
	PeerId peerId = 0;
	TopicRootId topicRootId = kNoTopic;
	MsgId msgId = kNoMsgId;
	SenderId senderId = 0;
	TimeId date = 0;
	TimeId ttlPeriod = 0;
	MsgId replyToMsgId = 0;
	QString textPlain;
	QByteArray entitiesJson;
	QString mediaPath;
	QByteArray mediaMetaJson;

	[[nodiscard]] bool valid() const noexcept {
		return msgId != kNoMsgId && peerId != 0;
	}

	// Conservative estimate of owned heap bytes; used by the 32 MB ceiling.
	[[nodiscard]] std::size_t memoryFootprint() const noexcept {
		return sizeof(MessageSnapshot)
			+ static_cast<std::size_t>(textPlain.size()) * sizeof(QChar)
			+ static_cast<std::size_t>(entitiesJson.size())
			+ static_cast<std::size_t>(mediaPath.size()) * sizeof(QChar)
			+ static_cast<std::size_t>(mediaMetaJson.size());
	}
};

struct DeletedRecord {
	MessageSnapshot snapshot;
	TimeId deletedAt = 0;
	bool isTtlExpired = false;
	RowId rowId = 0;

	[[nodiscard]] bool valid() const noexcept {
		return snapshot.valid() && deletedAt != 0;
	}
};

struct EditedRevision {
	AccountId accountId = 0;
	PeerId peerId = 0;
	MsgId msgId = kNoMsgId;
	TimeId editDate = 0;
	QString oldText;
	QByteArray oldEntitiesJson;
	QString oldMediaPath;
	RowId revisionId = 0;

	[[nodiscard]] bool valid() const noexcept {
		return msgId != kNoMsgId && peerId != 0;
	}
};

struct ReadState {
	AccountId accountId = 0;
	PeerId peerId = 0;
	TopicRootId topicRootId = kNoTopic;
	MsgId localReadInboxMaxId = 0;
	MsgId serverReadInboxMaxId = 0;

	// Fix for AyuGramDesktop issue #134: the local watermark wins over the
	// server's MTPDdialog::vread_inbox_max_id() after a client restart.
	[[nodiscard]] MsgId effectiveReadMaxId() const noexcept {
		return (std::max)(localReadInboxMaxId, serverReadInboxMaxId);
	}
};

struct StoryRead {
	AccountId accountId = 0;
	PeerId peerId = 0;
	StoryId maxStoryId = 0;
};

struct MessageIdRange {
	MsgId minId = 0;
	MsgId maxId = 0;

	[[nodiscard]] bool contains(MsgId id) const noexcept {
		return id >= minId && id <= maxId;
	}
};

using Embedding = std::vector<std::int8_t>; // int8[384], cosine, sqlite-vec vec0

struct EmbeddingRecord {
	RowId msgRowId = 0;
	PeerId peerId = 0;
	Embedding embedding;
	AccountId accountId = 0;

	[[nodiscard]] bool valid() const noexcept {
		return msgRowId != 0
			&& accountId != 0
			&& peerId != 0
			&& embedding.size() == kEmbeddingDimensions;
	}
};

struct FtsRecord {
	RowId msgRowId = 0;
	PeerId peerId = 0;
	MsgId msgId = 0;
	QString textPlain;
	AccountId accountId = 0;
	TopicRootId topicRootId = kNoTopic;
};

enum class SearchSource {
	Lexical,
	Semantic,
};

struct SearchHit {
	RowId msgRowId = 0;
	PeerId peerId = 0;
	MsgId msgId = 0;
	QString textPlain;
	float score = 0.F;
	int vectorRank = 0;
	int lexicalRank = 0;
	SearchSource source = SearchSource::Lexical;
	AccountId accountId = 0;
	TopicRootId topicRootId = kNoTopic;

	[[nodiscard]] bool operator<(const SearchHit &other) const noexcept {
		return score > other.score; // descending score for std::sort
	}
};

enum class DeletedIndicator {
	TrashBadge,
	DimmedBubble,
	TrashBadgeAndDimmedBubble,
};

// Bit flags; kept as a plain enum + helpers so this header stays Qt-meta-free.
enum class GhostSubMode : std::uint32_t {
	ReadReceipts = 1U << 0,
	Stories = 1U << 1,
	OnlineStatus = 1U << 2,
	TypingActions = 1U << 3,
};
using GhostSubModes = std::uint32_t;

inline constexpr GhostSubModes kAllGhostSubModes = 0x0FU;

[[nodiscard]] constexpr GhostSubModes ghostBit(GhostSubMode mode) noexcept {
	return static_cast<GhostSubModes>(mode);
}

[[nodiscard]] constexpr bool ghostHas(
		GhostSubModes mask,
		GhostSubMode mode) noexcept {
	return (mask & ghostBit(mode)) != 0;
}

constexpr void ghostSet(GhostSubModes &mask, GhostSubMode mode, bool on) noexcept {
	if (on) {
		mask |= ghostBit(mode);
	} else {
		mask &= ~ghostBit(mode);
	}
}

// Result of the pre-flight AST compatibility classifier (Module C).
enum class CompatProfile {
	DesktopCompatible, // Profile A: pure protocol/settings/event plugins
	PartialShim,       // Profile B: JVM controller shims available
	AndroidUiOnly,     // Profile B: Android View/Xposed hooks, no-op guarded
	Rejected,          // metadata invalid or SDK version unsupported
};

struct PluginMeta {
	QString id;
	QString name;
	QString description;
	QString author;
	QString version = QStringLiteral("1.0");
	QString icon;
	QString appVersion;
	QString sdkVersion;
	QString category = QStringLiteral("tools");
	QStringList requirements;
	QString filePath;
	CompatProfile profile = CompatProfile::Rejected;
	QString rejectionReason;
	QStringList warnings;

	[[nodiscard]] bool enabled() const noexcept {
		return profile != CompatProfile::Rejected;
	}
};

// Hashable composite keys for the partition maps in the L1 cache and DB.
struct PeerKey {
	AccountId accountId = 0;
	PeerId peerId = 0;

	[[nodiscard]] bool operator==(const PeerKey &o) const noexcept {
		return accountId == o.accountId && peerId == o.peerId;
	}
};

struct PeerMsgKey {
	AccountId accountId = 0;
	PeerId peerId = 0;
	MsgId msgId = 0;

	[[nodiscard]] bool operator==(const PeerMsgKey &o) const noexcept {
		return accountId == o.accountId
			&& peerId == o.peerId
			&& msgId == o.msgId;
	}
};

struct PeerTopicKey {
	AccountId accountId = 0;
	PeerId peerId = 0;
	TopicRootId topicRootId = kNoTopic;

	[[nodiscard]] bool operator==(const PeerTopicKey &o) const noexcept {
		return accountId == o.accountId
			&& peerId == o.peerId
			&& topicRootId == o.topicRootId;
	}
};

[[nodiscard]] inline std::uint64_t mix64(std::uint64_t x) noexcept {
	x ^= x >> 30;
	x *= 0xBF58476D1CE4E5B9ULL;
	x ^= x >> 27;
	x *= 0x94D049BB133111EBULL;
	x ^= x >> 31;
	return x;
}

} // namespace Spark

namespace std {

template<>
struct hash<Spark::PeerKey> {
	[[nodiscard]] std::size_t operator()(const Spark::PeerKey &k) const noexcept {
		return static_cast<std::size_t>(Spark::mix64(
			static_cast<std::uint64_t>(k.accountId)
			^ (static_cast<std::uint64_t>(k.peerId) << 1)));
	}
};

template<>
struct hash<Spark::PeerMsgKey> {
	[[nodiscard]] std::size_t operator()(const Spark::PeerMsgKey &k) const noexcept {
		auto h = Spark::mix64(static_cast<std::uint64_t>(k.accountId));
		h ^= Spark::mix64(static_cast<std::uint64_t>(k.peerId) + 0x9E3779B9ULL);
		h ^= Spark::mix64(static_cast<std::uint64_t>(k.msgId) + 0x85EBCA6BULL);
		return static_cast<std::size_t>(h);
	}
};

template<>
struct hash<Spark::PeerTopicKey> {
	[[nodiscard]] std::size_t operator()(const Spark::PeerTopicKey &k) const noexcept {
		auto h = Spark::mix64(static_cast<std::uint64_t>(k.accountId));
		h ^= Spark::mix64(static_cast<std::uint64_t>(k.peerId) + 0x9E3779B9ULL);
		h ^= Spark::mix64(static_cast<std::uint64_t>(k.topicRootId) + 0xC2B2AE35ULL);
		return static_cast<std::size_t>(h);
	}
};

} // namespace std
