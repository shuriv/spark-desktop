// Spark Desktop - Expanded On-Demand AI Model Catalog (LLMs, Whisper STT,
// 384-dim INT8 ONNX Embeddings, and user Custom GGUF registry).
// Models are NEVER pre-downloaded; only the 3 packaged defaults ship on disk.
#pragma once

#include <QtCore/QString>
#include <QtCore/QVector>

#include <cstdint>

namespace Spark {

enum class AiModelCategory : int {
	Llm = 0,
	Whisper = 1,
	Embedding = 2,
};

enum class AiModelTier : int {
	PackagedDefault = 0,
	Compact = 1,
	Balanced = 2,
	HighQuality = 3,
	Custom = 4,
};

struct AiModelFileSpec final {
	QString fileName;
	QString url;
	qint64 bytes = 0;
	QString sha256;
};

struct AiModelCatalogEntry final {
	QString id;
	QString displayName;
	AiModelCategory category = AiModelCategory::Llm;
	AiModelTier tier = AiModelTier::Compact;
	double minRamGb = 0.0;
	double minVramGb = 0.0;
	int embeddingDim = 0; // Strictly 384 for Embedding category
	bool isPackagedDefault = false;
	QString summaryEn;
	QString summaryRu;
	QString summaryDe;
	QVector<AiModelFileSpec> files;

	[[nodiscard]] qint64 totalBytes() const;
	[[nodiscard]] QString primaryFileName() const;
	[[nodiscard]] QString sizeLabel() const;
};

struct CustomGgufEntry final {
	QString id;
	QString displayName;
	QString filePath;
	QString sourceUrl;
	qint64 bytes = 0;
};

class ModelCatalog final {
public:
	[[nodiscard]] static const QVector<AiModelCatalogEntry> &curatedEntries();
	[[nodiscard]] static const AiModelCatalogEntry *findById(const QString &id);

	[[nodiscard]] static QString writableModelsDir();
	[[nodiscard]] static QString packagedModelsDir();
	[[nodiscard]] static QString transferIdFor(const QString &entryId);

	// Resolves primary file path on disk (packaged default or user models dir).
	// For multi-file bundles (ONNX + tokenizer.json), requires ALL bundle files present.
	[[nodiscard]] static QString resolveInstalledPrimaryPath(const AiModelCatalogEntry &entry);
	[[nodiscard]] static bool isPackagedOnDisk(const AiModelCatalogEntry &entry);

	// Enqueues an on-demand download through process-lifetime AssetInstaller.
	static bool enqueueInstall(
		const AiModelCatalogEntry &entry,
		QString *outError = nullptr);

	// Deletes user-downloaded model files (never deletes packaged defaults).
	static bool deleteInstalled(
		const AiModelCatalogEntry &entry,
		qint64 *outFreedBytes = nullptr,
		QString *outError = nullptr);

	// Custom GGUF models persisted in <appDataDir>/models-manifest.json
	[[nodiscard]] static QVector<CustomGgufEntry> customGgufEntries();
	static bool importLocalCustomGguf(
		const QString &sourcePath,
		QString *outError = nullptr);
	static bool enqueueCustomGgufUrl(
		const QString &httpsUrl,
		const QString &displayName,
		QString *outTransferId = nullptr,
		QString *outError = nullptr);
	static void registerCompletedCustomGguf(
		const QString &displayName,
		const QString &targetPath,
		const QString &sourceUrl);
	static bool removeCustomGguf(
		const QString &id,
		bool deleteFileFromDisk,
		QString *outError = nullptr);
};

} // namespace Spark
