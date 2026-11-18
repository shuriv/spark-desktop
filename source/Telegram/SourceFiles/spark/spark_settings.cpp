#include "spark/spark_settings.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QDir>
#include <QtCore/QFileInfo>
#include <QtCore/QMutex>
#include <QtCore/QMutexLocker>
#include <QtCore/QSettings>
#include <QtCore/QStandardPaths>
#include <QtCore/QVariant>
#include <QtCore/QtGlobal>

#include <unordered_map>

namespace Spark {
namespace {

constexpr auto kGroup = "SparkDesktop";

QString AbsoluteAppData() {
	const auto overridden = qEnvironmentVariable("SPARK_PROFILE_DIR");
	const auto root = overridden.isEmpty()
		? QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)
		: overridden;
	const auto path = QFileInfo(root).isAbsolute()
		? root : QDir::current().absoluteFilePath(root);
	QDir().mkpath(path + QStringLiteral("/SparkDesktop/tdata"));
	return path + QStringLiteral("/SparkDesktop");
}

QString SettingsFile() {
	if (!qEnvironmentVariable("SPARK_PROFILE_DIR").isEmpty()) {
		return AbsoluteAppData() + QStringLiteral("/settings.ini");
	}
	return QSettings(QSettings::IniFormat, QSettings::UserScope,
		QStringLiteral("SparkDesktop"), QStringLiteral("Spark")).fileName();
}

QString ModelFile(const QString &name) {
	const auto packaged = QCoreApplication::applicationDirPath()
		+ QStringLiteral("/spark_runtime/models/") + name;
	return QFileInfo::exists(packaged) ? packaged
		: AbsoluteAppData() + QStringLiteral("/models/") + name;
}

} // namespace

struct SparkSettings::State {
	QMutex mutex;
	QSettings store;
	rpl::event_stream<QString> changes;
	std::unordered_map<PeerId, GhostSubModes> peerOverrides;

	State() : store(SettingsFile(), QSettings::IniFormat) {
		store.beginGroup(QString::fromUtf8(kGroup));
		const auto size = store.beginReadArray(QStringLiteral("GhostPeerOverrides"));
		for (auto i = 0; i < size; ++i) {
			store.setArrayIndex(i);
			const auto peer = static_cast<PeerId>(
				store.value(QStringLiteral("peerId")).toLongLong());
			const auto mask = static_cast<GhostSubModes>(
				store.value(QStringLiteral("mask"), 0).toULongLong());
			if (peer != 0) {
				peerOverrides.emplace(peer, mask);
			}
		}
		store.endArray();
	}
};

SparkSettings::State &SparkSettings::state() {
	static State instance;
	return instance;
}

void SparkSettings::publish(const QString &key) {
	state().changes.fire_copy(key);
}

rpl::producer<QString> SparkSettings::changes() {
	return state().changes.events();
}

void SparkSettings::sync() {
	QMutexLocker locker(&state().mutex);
	state().store.sync();
}

namespace {

template <typename T>
T Read(const QString &key, const T &fallback) {
	QMutexLocker locker(&SparkSettings::state().mutex);
	const QVariant stored = SparkSettings::state().store.value(
		key,
		QVariant::fromValue(fallback));
	return stored.value<T>();
}

template <typename T>
void Write(const QString &key, const T &value, bool publishChange = true) {
	{
		QMutexLocker locker(&SparkSettings::state().mutex);
		SparkSettings::state().store.setValue(key, QVariant::fromValue(value));
		SparkSettings::state().store.sync();
	}
	if (publishChange) {
		SparkSettings::publish(key);
	}
}

QString ReadString(const QString &key, const QString &fallback) {
	QMutexLocker locker(&SparkSettings::state().mutex);
	return SparkSettings::state().store.value(key, fallback).toString();
}

void WriteString(const QString &key, const QString &value) {
	{
		QMutexLocker locker(&SparkSettings::state().mutex);
		SparkSettings::state().store.setValue(key, value);
		SparkSettings::state().store.sync();
	}
	SparkSettings::publish(key);
}

QString ReadModelPath(const QString &key, const QString &defaultFileName) {
	const auto stored = ReadString(key, QString()).trimmed();
	if (!stored.isEmpty() && QFileInfo::exists(stored)) {
		return stored;
	}
	const auto candidate = ModelFile(defaultFileName);
	if (QFileInfo::exists(candidate)) {
		return candidate;
	}
	return stored.isEmpty() ? candidate : stored;
}

} // namespace

QString SparkSettings::appDataDir() {
	return AbsoluteAppData();
}

QString SparkSettings::databasePath() {
	const auto configured = ReadString(
		QStringLiteral("databasePath"), QString());
	if (!configured.isEmpty()) {
		return configured;
	}
	return appDataDir() + QStringLiteral("/tdata/spark_storage.db");
}

void SparkSettings::setDatabasePath(const QString &value) {
	WriteString(QStringLiteral("databasePath"), value);
}

QString SparkSettings::mediaVaultDir() {
	const auto path = appDataDir() + QStringLiteral("/tdata/spark_media_vault");
	QDir().mkpath(path);
	return path;
}

// ---- Module A -------------------------------------------------------------

bool SparkSettings::saveSelfDeleted() {
	return Read<bool>(QStringLiteral("saveSelfDeleted"), true);
}

void SparkSettings::setSaveSelfDeleted(bool value) {
	Write<bool>(QStringLiteral("saveSelfDeleted"), value);
}

bool SparkSettings::saveTtlExpiredMessages() {
	return Read<bool>(QStringLiteral("saveTtlExpiredMessages"), false);
}

void SparkSettings::setSaveTtlExpiredMessages(bool value) {
	Write<bool>(QStringLiteral("saveTtlExpiredMessages"), value);
}

DeletedIndicator SparkSettings::deletedIndicator() {
	return static_cast<DeletedIndicator>(Read<int>(
		QStringLiteral("deletedIndicator"),
		static_cast<int>(DeletedIndicator::TrashBadgeAndDimmedBubble)));
}

void SparkSettings::setDeletedIndicator(DeletedIndicator value) {
	Write<int>(QStringLiteral("deletedIndicator"), static_cast<int>(value));
}

qreal SparkSettings::deletedBubbleOpacity() {
	return Read<qreal>(QStringLiteral("deletedBubbleOpacity"), 0.65);
}

void SparkSettings::setDeletedBubbleOpacity(qreal value) {
	Write<qreal>(QStringLiteral("deletedBubbleOpacity"),
		qBound(qreal(0.1), value, qreal(1.0)));
}

// ---- Module B -------------------------------------------------------------

GhostSubModes SparkSettings::ghostSubModes() {
	return static_cast<GhostSubModes>(Read<unsigned long long>(
		QStringLiteral("ghostSubModes"),
		static_cast<unsigned long long>(kAllGhostSubModes)));
}

void SparkSettings::setGhostSubModes(GhostSubModes value) {
	Write<unsigned long long>(QStringLiteral("ghostSubModes"),
		static_cast<unsigned long long>(value & kAllGhostSubModes));
}

bool SparkSettings::ghostEnabled(GhostSubMode mode) {
	return ghostHas(ghostSubModes(), mode);
}

std::optional<GhostSubModes> SparkSettings::ghostPeerOverride(PeerId peerId) {
	QMutexLocker locker(&state().mutex);
	const auto it = state().peerOverrides.find(peerId);
	if (it == state().peerOverrides.end()) {
		return std::nullopt;
	}
	return it->second;
}

bool SparkSettings::ghostEnabledFor(PeerId peerId, GhostSubMode mode) {
	const auto override = ghostPeerOverride(peerId);
	return ghostHas(override.value_or(ghostSubModes()), mode);
}

void SparkSettings::setGhostPeerOverride(PeerId peerId, GhostSubModes mask) {
	{
		QMutexLocker locker(&state().mutex);
		auto &s = state();
		s.peerOverrides[peerId] = mask & kAllGhostSubModes;

		s.store.beginWriteArray(QStringLiteral("GhostPeerOverrides"),
			static_cast<int>(s.peerOverrides.size()));
		auto index = 0;
		for (const auto &[peer, value] : s.peerOverrides) {
			s.store.setArrayIndex(index++);
			s.store.setValue(QStringLiteral("peerId"),
				static_cast<long long>(peer));
			s.store.setValue(QStringLiteral("mask"),
				static_cast<unsigned long long>(value));
		}
		s.store.endArray();
	}
	publish(QStringLiteral("GhostPeerOverrides"));
}

void SparkSettings::clearGhostPeerOverride(PeerId peerId) {
	{
		QMutexLocker locker(&state().mutex);
		auto &s = state();
		s.peerOverrides.erase(peerId);
		s.store.remove(QStringLiteral("GhostPeerOverrides"));
		s.store.beginWriteArray(QStringLiteral("GhostPeerOverrides"),
			static_cast<int>(s.peerOverrides.size()));
		auto index = 0;
		for (const auto &[peer, value] : s.peerOverrides) {
			s.store.setArrayIndex(index++);
			s.store.setValue(QStringLiteral("peerId"),
				static_cast<long long>(peer));
			s.store.setValue(QStringLiteral("mask"),
				static_cast<unsigned long long>(value));
		}
		s.store.endArray();
	}
	publish(QStringLiteral("GhostPeerOverrides"));
}

bool SparkSettings::sendReadOnOutgoing() {
	return Read<bool>(QStringLiteral("sendReadOnOutgoing"), false);
}

void SparkSettings::setSendReadOnOutgoing(bool value) {
	Write<bool>(QStringLiteral("sendReadOnOutgoing"), value);
}

// ---- Module C -------------------------------------------------------------

QString SparkSettings::pythonHome() {
	const auto configured = ReadString(QStringLiteral("pythonHome"), QString());
	if (!configured.isEmpty()) {
		return configured;
	}
	const auto packaged = QCoreApplication::applicationDirPath()
		+ QStringLiteral("/spark_runtime/python");
	return QFileInfo::exists(packaged + QStringLiteral("/Lib/encodings/__init__.py"))
		? packaged : appDataDir() + QStringLiteral("/python311");
}

void SparkSettings::setPythonHome(const QString &value) {
	WriteString(QStringLiteral("pythonHome"), value);
}

QString SparkSettings::pluginsDir() {
	const auto configured = ReadString(QStringLiteral("pluginsDir"), QString());
	const auto path = configured.isEmpty()
		? appDataDir() + QStringLiteral("/tdata/plugins")
		: configured;
	QDir().mkpath(path);
	return path;
}

void SparkSettings::setPluginsDir(const QString &value) {
	WriteString(QStringLiteral("pluginsDir"), value);
}

QString SparkSettings::sitePackagesDir() {
	const auto path = pluginsDir() + QStringLiteral("/site-packages");
	QDir().mkpath(path);
	return path;
}

QString SparkSettings::pipExecutable() {
	return pythonHome() + QStringLiteral("/python.exe");
}

bool SparkSettings::pluginsEnabled() {
	return Read<bool>(QStringLiteral("pluginsEnabled"), true);
}

void SparkSettings::setPluginsEnabled(bool value) {
	Write<bool>(QStringLiteral("pluginsEnabled"), value);
}

// ---- Module D -------------------------------------------------------------

QString SparkSettings::llmModelPath() {
	return ReadModelPath(
		QStringLiteral("llmModelPath"),
		QStringLiteral("Qwen2.5-0.5B-Instruct-Q4_K_M.gguf"));
}

void SparkSettings::setLlmModelPath(const QString &value) {
	WriteString(QStringLiteral("llmModelPath"), value.trimmed());
}

QString SparkSettings::defaultLlmModelPath() {
	return ModelFile(QStringLiteral("Qwen2.5-0.5B-Instruct-Q4_K_M.gguf"));
}

QString SparkSettings::whisperModelPath() {
	return ReadModelPath(
		QStringLiteral("whisperModelPath"),
		QStringLiteral("ggml-base.bin"));
}

void SparkSettings::setWhisperModelPath(const QString &value) {
	WriteString(QStringLiteral("whisperModelPath"), value.trimmed());
}

QString SparkSettings::defaultWhisperModelPath() {
	return ModelFile(QStringLiteral("ggml-base.bin"));
}

QString SparkSettings::embeddingModelPath() {
	return ReadModelPath(
		QStringLiteral("embeddingModelPath"),
		QStringLiteral("multilingual-e5-small-int8.onnx"));
}

void SparkSettings::setEmbeddingModelPath(const QString &value) {
	WriteString(QStringLiteral("embeddingModelPath"), value.trimmed());
}

QString SparkSettings::defaultEmbeddingModelPath() {
	return ModelFile(QStringLiteral("multilingual-e5-small-int8.onnx"));
}

QString SparkSettings::aiTargetLanguage() {
	const auto value = ReadString(
		QStringLiteral("aiTargetLanguage"),
		QStringLiteral("Russian")).trimmed();
	return value.isEmpty() ? QStringLiteral("Russian") : value;
}

void SparkSettings::setAiTargetLanguage(const QString &value) {
	const auto trimmed = value.trimmed();
	WriteString(
		QStringLiteral("aiTargetLanguage"),
		trimmed.isEmpty() ? QStringLiteral("Russian") : trimmed);
}

int SparkSettings::llmThreads() {
	return qBound(1, Read<int>(QStringLiteral("llmThreads"), 6), 64);
}

void SparkSettings::setLlmThreads(int value) {
	Write<int>(QStringLiteral("llmThreads"), qBound(1, value, 64));
}

int SparkSettings::embeddingThreads() {
	return qBound(1, Read<int>(QStringLiteral("embeddingThreads"), 2), 16);
}

void SparkSettings::setEmbeddingThreads(int value) {
	Write<int>(QStringLiteral("embeddingThreads"), qBound(1, value, 16));
}

int SparkSettings::llmContextSize() {
	return qBound(512, Read<int>(QStringLiteral("llmContextSize"), 4096), 32768);
}

void SparkSettings::setLlmContextSize(int value) {
	Write<int>(QStringLiteral("llmContextSize"), qBound(512, value, 32768));
}

bool SparkSettings::useVulkan() {
	return Read<bool>(QStringLiteral("useVulkan"), false);
}

void SparkSettings::setUseVulkan(bool value) {
	Write<bool>(QStringLiteral("useVulkan"), value);
}

bool SparkSettings::useDirectML() {
	return Read<bool>(QStringLiteral("useDirectML"), false);
}

void SparkSettings::setUseDirectML(bool value) {
	Write<bool>(QStringLiteral("useDirectML"), value);
}

bool SparkSettings::useCoreML() {
	return Read<bool>(QStringLiteral("useCoreML"), false);
}

void SparkSettings::setUseCoreML(bool value) {
	Write<bool>(QStringLiteral("useCoreML"), value);
}

bool SparkSettings::semanticSearchEnabled() {
	return Read<bool>(QStringLiteral("semanticSearchEnabled"), true);
}

void SparkSettings::setSemanticSearchEnabled(bool value) {
	Write<bool>(QStringLiteral("semanticSearchEnabled"), value);
}

bool SparkSettings::voiceTranscriptionEnabled() {
	return Read<bool>(QStringLiteral("voiceTranscriptionEnabled"), true);
}

void SparkSettings::setVoiceTranscriptionEnabled(bool value) {
	Write<bool>(QStringLiteral("voiceTranscriptionEnabled"), value);
}

// ---- Module E -------------------------------------------------------------

bool SparkSettings::sanitizeUrls() {
	return Read<bool>(QStringLiteral("sanitizeUrls"), true);
}

void SparkSettings::setSanitizeUrls(bool value) {
	Write<bool>(QStringLiteral("sanitizeUrls"), value);
}

bool SparkSettings::stripZeroWidthWatermarks() {
	return Read<bool>(QStringLiteral("stripZeroWidthWatermarks"), true);
}

void SparkSettings::setStripZeroWidthWatermarks(bool value) {
	Write<bool>(QStringLiteral("stripZeroWidthWatermarks"), value);
}

bool SparkSettings::encryptedArchive() {
	return Read<bool>(QStringLiteral("encryptedArchive"), true);
}

void SparkSettings::setEncryptedArchive(bool value) {
	Write<bool>(QStringLiteral("encryptedArchive"), value);
}

bool SparkSettings::streamerMode() {
	return Read<bool>(QStringLiteral("streamerMode"), false);
}

void SparkSettings::setStreamerMode(bool value) {
	Write<bool>(QStringLiteral("streamerMode"), value);
}

int SparkSettings::bubbleCornerRadius() {
	return qBound(4, Read<int>(QStringLiteral("bubbleCornerRadius"), 17), 24);
}

void SparkSettings::setBubbleCornerRadius(int value) {
	Write<int>(QStringLiteral("bubbleCornerRadius"), qBound(4, value, 24));
}

bool SparkSettings::hideStoriesShelf() {
	return Read<bool>(QStringLiteral("hideStoriesShelf"), false);
}

void SparkSettings::setHideStoriesShelf(bool value) {
	Write<bool>(QStringLiteral("hideStoriesShelf"), value);
}

bool SparkSettings::hideFolderUnreadBadges() {
	return Read<bool>(QStringLiteral("hideFolderUnreadBadges"), false);
}

void SparkSettings::setHideFolderUnreadBadges(bool value) {
	Write<bool>(QStringLiteral("hideFolderUnreadBadges"), value);
}

bool SparkSettings::hideAllChatsTab() {
	return Read<bool>(QStringLiteral("hideAllChatsTab"), false);
}

void SparkSettings::setHideAllChatsTab(bool value) {
	Write<bool>(QStringLiteral("hideAllChatsTab"), value);
}

bool SparkSettings::hideSponsoredMessages() {
	return Read<bool>(QStringLiteral("hideSponsoredMessages"), true);
}

void SparkSettings::setHideSponsoredMessages(bool value) {
	Write<bool>(QStringLiteral("hideSponsoredMessages"), value);
}

bool SparkSettings::hideSimilarChannels() {
	return Read<bool>(QStringLiteral("hideSimilarChannels"), false);
}

void SparkSettings::setHideSimilarChannels(bool value) {
	Write<bool>(QStringLiteral("hideSimilarChannels"), value);
}

bool SparkSettings::hideMessageReactions() {
	return Read<bool>(QStringLiteral("hideMessageReactions"), false);
}

void SparkSettings::setHideMessageReactions(bool value) {
	Write<bool>(QStringLiteral("hideMessageReactions"), value);
}

bool SparkSettings::centerChatTitle() {
	return Read<bool>(QStringLiteral("centerChatTitle"), false);
}

void SparkSettings::setCenterChatTitle(bool value) {
	Write<bool>(QStringLiteral("centerChatTitle"), value);
}

bool SparkSettings::sendMediaUncompressedByDefault() {
	return Read<bool>(QStringLiteral("sendMediaUncompressedByDefault"), false);
}

void SparkSettings::setSendMediaUncompressedByDefault(bool value) {
	Write<bool>(QStringLiteral("sendMediaUncompressedByDefault"), value);
}

bool SparkSettings::confirmStickerGifSend() {
	return Read<bool>(QStringLiteral("confirmStickerGifSend"), false);
}

void SparkSettings::setConfirmStickerGifSend(bool value) {
	Write<bool>(QStringLiteral("confirmStickerGifSend"), value);
}

bool SparkSettings::showProfilePeerIdAndDc() {
	return Read<bool>(QStringLiteral("showProfilePeerIdAndDc"), true);
}

void SparkSettings::setShowProfilePeerIdAndDc(bool value) {
	Write<bool>(QStringLiteral("showProfilePeerIdAndDc"), value);
}

} // namespace Spark
