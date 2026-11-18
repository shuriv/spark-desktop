// Spark Desktop - persistent, thread-safe settings facade.
// All Spark subsystems read configuration through these static accessors;
// the UI never reaches into QSettings directly.
#pragma once

#include "spark/spark_types.h"

#include <QtCore/QString>
#include <QtCore/QtGlobal>

#include <rpl/event_stream.h>
#include <rpl/producer.h>

#include <optional>

namespace Spark {

class SparkSettings final {
public:
	// ---- Module A: anti-delete -------------------------------------------
	[[nodiscard]] static bool saveSelfDeleted();
	static void setSaveSelfDeleted(bool value);

	[[nodiscard]] static bool saveTtlExpiredMessages();
	static void setSaveTtlExpiredMessages(bool value);

	[[nodiscard]] static DeletedIndicator deletedIndicator();
	static void setDeletedIndicator(DeletedIndicator value);

	[[nodiscard]] static qreal deletedBubbleOpacity();
	static void setDeletedBubbleOpacity(qreal value);

	// ---- Module B: ghost mode --------------------------------------------
	[[nodiscard]] static GhostSubModes ghostSubModes();
	static void setGhostSubModes(GhostSubModes value);
	[[nodiscard]] static bool ghostEnabled(GhostSubMode mode);

	// Per-peer overrides. An override, when present, fully replaces the global
	// mask for that peer (a value of 0 disables every ghost sub-mode there).
	static void setGhostPeerOverride(PeerId peerId, GhostSubModes mask);
	static void clearGhostPeerOverride(PeerId peerId);
	[[nodiscard]] static std::optional<GhostSubModes> ghostPeerOverride(
		PeerId peerId);
	[[nodiscard]] static bool ghostEnabledFor(
		PeerId peerId,
		GhostSubMode mode);

	[[nodiscard]] static bool sendReadOnOutgoing();
	static void setSendReadOnOutgoing(bool value);

	// ---- Module C: embedded Python / plugins ------------------------------
	[[nodiscard]] static QString pythonHome();
	static void setPythonHome(const QString &value);
	[[nodiscard]] static QString pluginsDir();
	static void setPluginsDir(const QString &value);
	[[nodiscard]] static QString sitePackagesDir();
	[[nodiscard]] static QString pipExecutable();
	[[nodiscard]] static bool pluginsEnabled();
	static void setPluginsEnabled(bool value);

	// ---- Module D: local AI ----------------------------------------------
	[[nodiscard]] static QString llmModelPath();
	static void setLlmModelPath(const QString &value);
	[[nodiscard]] static QString defaultLlmModelPath();
	[[nodiscard]] static QString whisperModelPath();
	static void setWhisperModelPath(const QString &value);
	[[nodiscard]] static QString defaultWhisperModelPath();
	[[nodiscard]] static QString embeddingModelPath();
	static void setEmbeddingModelPath(const QString &value);
	[[nodiscard]] static QString defaultEmbeddingModelPath();
	[[nodiscard]] static QString aiTargetLanguage();
	static void setAiTargetLanguage(const QString &value);
	[[nodiscard]] static int llmThreads();
	static void setLlmThreads(int value);
	[[nodiscard]] static int embeddingThreads();
	static void setEmbeddingThreads(int value);
	[[nodiscard]] static int llmContextSize();
	static void setLlmContextSize(int value);
	[[nodiscard]] static bool useVulkan();
	static void setUseVulkan(bool value);
	[[nodiscard]] static bool useDirectML();
	static void setUseDirectML(bool value);
	[[nodiscard]] static bool useCoreML();
	static void setUseCoreML(bool value);
	[[nodiscard]] static bool semanticSearchEnabled();
	static void setSemanticSearchEnabled(bool value);
	[[nodiscard]] static bool voiceTranscriptionEnabled();
	static void setVoiceTranscriptionEnabled(bool value);

	// ---- Module E: privacy, UI & customization ---------------------------
	[[nodiscard]] static bool sanitizeUrls();
	static void setSanitizeUrls(bool value);
	[[nodiscard]] static bool stripZeroWidthWatermarks();
	static void setStripZeroWidthWatermarks(bool value);
	[[nodiscard]] static bool encryptedArchive();
	static void setEncryptedArchive(bool value);
	[[nodiscard]] static bool streamerMode();
	static void setStreamerMode(bool value);

	[[nodiscard]] static int bubbleCornerRadius();
	static void setBubbleCornerRadius(int value);
	[[nodiscard]] static bool hideStoriesShelf();
	static void setHideStoriesShelf(bool value);
	[[nodiscard]] static bool hideFolderUnreadBadges();
	static void setHideFolderUnreadBadges(bool value);
	[[nodiscard]] static bool hideAllChatsTab();
	static void setHideAllChatsTab(bool value);
	[[nodiscard]] static bool hideSponsoredMessages();
	static void setHideSponsoredMessages(bool value);
	[[nodiscard]] static bool hideSimilarChannels();
	static void setHideSimilarChannels(bool value);
	[[nodiscard]] static bool hideMessageReactions();
	static void setHideMessageReactions(bool value);
	[[nodiscard]] static bool centerChatTitle();
	static void setCenterChatTitle(bool value);
	[[nodiscard]] static bool sendMediaUncompressedByDefault();
	static void setSendMediaUncompressedByDefault(bool value);
	[[nodiscard]] static bool confirmStickerGifSend();
	static void setConfirmStickerGifSend(bool value);
	[[nodiscard]] static bool showProfilePeerIdAndDc();
	static void setShowProfilePeerIdAndDc(bool value);

	// ---- Storage ----------------------------------------------------------
	[[nodiscard]] static QString appDataDir();
	[[nodiscard]] static QString databasePath();
	static void setDatabasePath(const QString &value);
	[[nodiscard]] static QString mediaVaultDir();

	// Reactive change notification. Emits the QSettings key that changed;
	// consumers filter via rpl::filter / rpl::map, never by polling.
	[[nodiscard]] static rpl::producer<QString> changes();

	// Flush pending QSettings writes. Safe to call from any thread.
	static void sync();

	// Internal: shared state for the QSettings-backed accessors below.
	// Public only so the file-local read/write helpers in spark_settings.cpp
	// can reach the mutex; never call from outside this translation unit.
	struct State;
	[[nodiscard]] static State &state();
	static void publish(const QString &key);
};

} // namespace Spark
