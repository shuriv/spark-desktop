// Spark Desktop - Verified On-Demand AI Model Catalog implementation.
// All URLs are commit-pinned Hugging Face resolve links with verified SHA-256 digests.
#include "spark/ai/spark_model_catalog.h"

#include "spark/core/spark_asset_installer.h"
#include "spark/spark_i18n.h"
#include "spark/spark_settings.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QCryptographicHash>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QUrl>

namespace Spark {
namespace {

[[nodiscard]] QString ManifestPath() {
	return SparkSettings::appDataDir() + QStringLiteral("/models-manifest.json");
}

[[nodiscard]] bool PathsSame(const QString &a, const QString &b) {
	if (a.isEmpty() || b.isEmpty()) {
		return false;
	}
	return QFileInfo(a).absoluteFilePath().compare(
		QFileInfo(b).absoluteFilePath(),
		Qt::CaseInsensitive) == 0;
}

[[nodiscard]] QString EmbeddingBundleDir(const AiModelCatalogEntry &entry) {
	return ModelCatalog::writableModelsDir()
		+ QStringLiteral("/embeddings/")
		+ entry.id;
}

[[nodiscard]] QString TargetPathForFile(
		const AiModelCatalogEntry &entry,
		const AiModelFileSpec &spec) {
	if (entry.category == AiModelCategory::Embedding && !entry.isPackagedDefault) {
		return EmbeddingBundleDir(entry) + QLatin1Char('/') + spec.fileName;
	}
	return ModelCatalog::writableModelsDir() + QLatin1Char('/') + spec.fileName;
}

void SaveCustomManifest(const QVector<CustomGgufEntry> &list) {
	QJsonArray arr;
	for (const auto &item : list) {
		QJsonObject o;
		o.insert(QStringLiteral("id"), item.id);
		o.insert(QStringLiteral("displayName"), item.displayName);
		o.insert(QStringLiteral("filePath"), item.filePath);
		o.insert(QStringLiteral("sourceUrl"), item.sourceUrl);
		o.insert(QStringLiteral("bytes"), item.bytes);
		arr.append(o);
	}
	QJsonObject root;
	root.insert(QStringLiteral("schemaVersion"), 1);
	root.insert(QStringLiteral("customGguf"), arr);
	QDir().mkpath(SparkSettings::appDataDir());
	QFile f(ManifestPath());
	if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
		f.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
		f.close();
	}
}

} // namespace

qint64 AiModelCatalogEntry::totalBytes() const {
	qint64 sum = 0;
	for (const auto &f : files) {
		sum += f.bytes;
	}
	return sum;
}

QString AiModelCatalogEntry::primaryFileName() const {
	return files.isEmpty() ? QString() : files.front().fileName;
}

QString AiModelCatalogEntry::sizeLabel() const {
	const qint64 bytes = totalBytes();
	if (bytes <= 0) {
		return QStringLiteral("~0 MB");
	}
	const double mb = static_cast<double>(bytes) / (1024.0 * 1024.0);
	if (mb >= 1024.0) {
		return QStringLiteral("~%1 GB").arg(QString::number(mb / 1024.0, 'f', 2));
	}
	return QStringLiteral("~%1 MB").arg(QString::number(mb, 'f', 0));
}

const QVector<AiModelCatalogEntry> &ModelCatalog::curatedEntries() {
	static const QVector<AiModelCatalogEntry> kEntries = {
		// ---- Chat & Summaries (LLMs: 1 packaged + 10 on-demand) -----------
		{
			QStringLiteral("qwen25-0.5b"),
			QStringLiteral("Qwen2.5-0.5B-Instruct (Default Packaged)"),
			AiModelCategory::Llm,
			AiModelTier::PackagedDefault,
			2.0,
			0.0,
			0,
			true,
			QStringLiteral("Built-in ultra-fast CPU model bundled with Spark."),
			QStringLiteral("Встроенная сверхбыстрая CPU-модель, идёт в комплекте со Spark."),
			QStringLiteral("Integriertes ultraschnelles CPU-Modell, in Spark enthalten."),
			{
				{ QStringLiteral("Qwen2.5-0.5B-Instruct-Q4_K_M.gguf"), QString(), 417333248LL, QString() },
			},
		},
		{
			QStringLiteral("gemma3-1b"),
			QStringLiteral("Gemma-3-1B-IT (Q4_K_M)"),
			AiModelCategory::Llm,
			AiModelTier::Compact,
			3.0,
			1.5,
			0,
			false,
			QStringLiteral("Fast multilingual 1B model by Google; great for quick replies."),
			QStringLiteral("Быстрая 1B модель от Google; отлично подходит для быстрых ответов."),
			QStringLiteral("Schnelles 1B-Modell von Google für schnelle Antworten."),
			{
				{
					QStringLiteral("google_gemma-3-1b-it-Q4_K_M.gguf"),
					QStringLiteral("https://huggingface.co/bartowski/google_gemma-3-1b-it-GGUF/resolve/116f76234503685a98f572982177b11d44ec8ff1/google_gemma-3-1b-it-Q4_K_M.gguf"),
					806058496LL,
					QStringLiteral("12bf0fff8815d5f73a3c9b586bd8fee8e7b248c935de70dec367679873d0f29d"),
				},
			},
		},
		{
			QStringLiteral("llama32-1b"),
			QStringLiteral("Llama-3.2-1B-Instruct (Q4_K_M)"),
			AiModelCategory::Llm,
			AiModelTier::Compact,
			3.0,
			1.5,
			0,
			false,
			QStringLiteral("Lightweight Meta 1B assistant with crisp instruction following."),
			QStringLiteral("Лёгкий ассистент Meta 1B для быстрых пересказов и правок."),
			QStringLiteral("Leichtgewichtiger Meta-1B-Assistent für kurze Zusammenfassungen."),
			{
				{
					QStringLiteral("Llama-3.2-1B-Instruct-Q4_K_M.gguf"),
					QStringLiteral("https://huggingface.co/bartowski/Llama-3.2-1B-Instruct-GGUF/resolve/067b946cf014b7c697f3654f621d577a3e3afd1c/Llama-3.2-1B-Instruct-Q4_K_M.gguf"),
					807694464LL,
					QStringLiteral("6f85a640a97cf2bf5b8e764087b1e83da0fdb51d7c9fab7d0fece9385611df83"),
				},
			},
		},
		{
			QStringLiteral("qwen25-1.5b"),
			QStringLiteral("Qwen2.5-1.5B-Instruct (Q4_K_M)"),
			AiModelCategory::Llm,
			AiModelTier::Compact,
			4.0,
			2.0,
			0,
			false,
			QStringLiteral("Strong Russian & English translation and rewrite quality on laptops."),
			QStringLiteral("Отличное качество русского/английского перевода и перефразирования."),
			QStringLiteral("Starke Übersetzungs- und Schreibqualität auf Laptops."),
			{
				{
					QStringLiteral("qwen2.5-1.5b-instruct-q4_k_m.gguf"),
					QStringLiteral("https://huggingface.co/Qwen/Qwen2.5-1.5B-Instruct-GGUF/resolve/91cad51170dc346986eccefdc2dd33a9da36ead9/qwen2.5-1.5b-instruct-q4_k_m.gguf"),
					1117320736LL,
					QStringLiteral("6a1a2eb6d15622bf3c96857206351ba97e1af16c30d7a74ee38970e434e9407e"),
				},
			},
		},
		{
			QStringLiteral("qwen3-1.7b"),
			QStringLiteral("Qwen3-1.7B (Q4_K_M)"),
			AiModelCategory::Llm,
			AiModelTier::Compact,
			4.0,
			2.0,
			0,
			false,
			QStringLiteral("Next-gen compact Qwen3 with sharp reasoning and multilingual chat."),
			QStringLiteral("Новое поколение компактной Qwen3 с улучшенным рассуждением."),
			QStringLiteral("Kompakte Qwen3-Generation mit verbessertem Reasoning."),
			{
				{
					QStringLiteral("Qwen3-1.7B-Q4_K_M.gguf"),
					QStringLiteral("https://huggingface.co/unsloth/Qwen3-1.7B-GGUF/resolve/d7f544eead698dbd1f15126ef60b45a1e1933222/Qwen3-1.7B-Q4_K_M.gguf"),
					1107409472LL,
					QStringLiteral("b139949c5bd74937ad8ed8c8cf3d9ffb1e99c866c823204dc42c0d91fa181897"),
				},
			},
		},
		{
			QStringLiteral("llama32-3b"),
			QStringLiteral("Llama-3.2-3B-Instruct (Q4_K_M)"),
			AiModelCategory::Llm,
			AiModelTier::Balanced,
			6.0,
			3.0,
			0,
			false,
			QStringLiteral("Balanced 3B general assistant for chat summaries and drafting."),
			QStringLiteral("Сбалансированная 3B модель для сводок чатов и написания ответов."),
			QStringLiteral("Ausgewogener 3B-Assistent für Chat-Zusammenfassungen."),
			{
				{
					QStringLiteral("Llama-3.2-3B-Instruct-Q4_K_M.gguf"),
					QStringLiteral("https://huggingface.co/bartowski/Llama-3.2-3B-Instruct-GGUF/resolve/5ab33fa94d1d04e903623ae72c95d1696f09f9e8/Llama-3.2-3B-Instruct-Q4_K_M.gguf"),
					2019377696LL,
					QStringLiteral("6c1a2b41161032677be168d354123594c0e6e67d2b9227c84f296ad037c728ff"),
				},
			},
		},
		{
			QStringLiteral("qwen25-3b"),
			QStringLiteral("Qwen2.5-3B-Instruct (Q4_K_M)"),
			AiModelCategory::Llm,
			AiModelTier::Balanced,
			6.0,
			3.0,
			0,
			false,
			QStringLiteral("Reliable 3B workhorse for RU/EN/DE chat digests and tone rewrites."),
			QStringLiteral("Надёжная 3B модель для дайджестов RU/EN/DE и рерайта стиля."),
			QStringLiteral("Zuverlässiges 3B-Modell für RU/EN/DE-Digests und Umformulierungen."),
			{
				{
					QStringLiteral("qwen2.5-3b-instruct-q4_k_m.gguf"),
					QStringLiteral("https://huggingface.co/Qwen/Qwen2.5-3B-Instruct-GGUF/resolve/7dabda4d13d513e3e842b20f0d435c732f172cbe/qwen2.5-3b-instruct-q4_k_m.gguf"),
					2104932768LL,
					QStringLiteral("626b4a6678b86442240e33df819e00132d3ba7dddfe1cdc4fbb18e0a9615c62d"),
				},
			},
		},
		{
			QStringLiteral("phi4-mini"),
			QStringLiteral("Phi-4-mini-instruct (Q4_K_M)"),
			AiModelCategory::Llm,
			AiModelTier::Balanced,
			8.0,
			3.5,
			0,
			false,
			QStringLiteral("Microsoft 3.8B model excelling at code, logic, and structured digests."),
			QStringLiteral("Модель Microsoft 3.8B — сильна в коде, логике и структурировании."),
			QStringLiteral("Microsoft 3.8B-Modell für Code, Logik und strukturierte Digests."),
			{
				{
					QStringLiteral("microsoft_Phi-4-mini-instruct-Q4_K_M.gguf"),
					QStringLiteral("https://huggingface.co/bartowski/microsoft_Phi-4-mini-instruct-GGUF/resolve/7ff82c2aaa4dde30121698a973765f39be5288c0/microsoft_Phi-4-mini-instruct-Q4_K_M.gguf"),
					2491874688LL,
					QStringLiteral("01999f17c39cc3074afae5e9c539bc82d45f2dd7faa3917c66cbef76fce8c0c2"),
				},
			},
		},
		{
			QStringLiteral("qwen3-4b"),
			QStringLiteral("Qwen3-4B (Q4_K_M)"),
			AiModelCategory::Llm,
			AiModelTier::Balanced,
			8.0,
			4.0,
			0,
			false,
			QStringLiteral("Best-in-class 4B quality for multilingual chat analysis."),
			QStringLiteral("Лучшее качество в классе 4B для анализа переписок и перевода."),
			QStringLiteral("Hervorragende 4B-Qualität für mehrsprachige Chat-Analysen."),
			{
				{
					QStringLiteral("Qwen3-4B-Q4_K_M.gguf"),
					QStringLiteral("https://huggingface.co/Qwen/Qwen3-4B-GGUF/resolve/bc640142c66e1fdd12af0bd68f40445458f3869b/Qwen3-4B-Q4_K_M.gguf"),
					2497280256LL,
					QStringLiteral("7485fe6f11af29433bc51cab58009521f205840f5b4ae3a32fa7f92e8534fdf5"),
				},
			},
		},
		{
			QStringLiteral("qwen25-7b"),
			QStringLiteral("Qwen2.5-7B-Instruct (Q4_K_M)"),
			AiModelCategory::Llm,
			AiModelTier::HighQuality,
			12.0,
			6.0,
			0,
			false,
			QStringLiteral("High-accuracy 7B desktop model for deep digests & coding."),
			QStringLiteral("Высокоточная 7B модель для глубоких сводок, переводов и кода."),
			QStringLiteral("Hochpräzises 7B-Desktop-Modell für tiefgehende Zusammenfassungen."),
			{
				{
					QStringLiteral("Qwen2.5-7B-Instruct-Q4_K_M.gguf"),
					QStringLiteral("https://huggingface.co/bartowski/Qwen2.5-7B-Instruct-GGUF/resolve/8911e8a47f92bac19d6f5c64a2e2095bd2f7d031/Qwen2.5-7B-Instruct-Q4_K_M.gguf"),
					4683074240LL,
					QStringLiteral("65b8fcd92af6b4fefa935c625d1ac27ea29dcb6ee14589c55a8f115ceaaa1423"),
				},
			},
		},
		{
			QStringLiteral("deepseek-r1-7b"),
			QStringLiteral("DeepSeek-R1-Distill-Qwen-7B (Q4_K_M)"),
			AiModelCategory::Llm,
			AiModelTier::HighQuality,
			12.0,
			6.0,
			0,
			false,
			QStringLiteral("Step-by-step reasoning 7B model for complex technical questions."),
			QStringLiteral("7B модель с пошаговым рассуждением для сложных задач и кода."),
			QStringLiteral("7B-Reasoning-Modell für komplexe technische Fragestellungen."),
			{
				{
					QStringLiteral("DeepSeek-R1-Distill-Qwen-7B-Q4_K_M.gguf"),
					QStringLiteral("https://huggingface.co/bartowski/DeepSeek-R1-Distill-Qwen-7B-GGUF/resolve/361004151d4f4f6b446dc5e6d46fbf4422a80d5f/DeepSeek-R1-Distill-Qwen-7B-Q4_K_M.gguf"),
					4683073504LL,
					QStringLiteral("731ece8d06dc7eda6f6572997feb9ee1258db0784827e642909d9b565641937b"),
				},
			},
		},

		// ---- Voice-to-Text (Whisper STT: 1 packaged + 4 on-demand) --------
		{
			QStringLiteral("whisper-base"),
			QStringLiteral("Whisper Base Multilingual (Default Packaged)"),
			AiModelCategory::Whisper,
			AiModelTier::PackagedDefault,
			1.5,
			0.0,
			0,
			true,
			QStringLiteral("Bundled multilingual voice & round-video transcriber."),
			QStringLiteral("Встроенная мультиязычная расшифровка голосовых и кружков."),
			QStringLiteral("Integrierter mehrsprachiger Sprach- und Videonachrichten-Transkribierer."),
			{
				{ QStringLiteral("ggml-base.bin"), QString(), 147951465LL, QString() },
			},
		},
		{
			QStringLiteral("whisper-tiny"),
			QStringLiteral("Whisper Tiny Multilingual (ggml-tiny.bin)"),
			AiModelCategory::Whisper,
			AiModelTier::Compact,
			1.0,
			0.0,
			0,
			false,
			QStringLiteral("Instant low-CPU transcription for quick voice messages."),
			QStringLiteral("Мгновенная лёгкая расшифровка с минимальной нагрузкой на CPU."),
			QStringLiteral("Sofortige, CPU-schonende Transkription kurzer Sprachnachrichten."),
			{
				{
					QStringLiteral("ggml-tiny.bin"),
					QStringLiteral("https://huggingface.co/ggerganov/whisper.cpp/resolve/5359861c739e955e79d9a303bcbc70fb988958b1/ggml-tiny.bin"),
					77691713LL,
					QStringLiteral("be07e048e1e599ad46341c8d2a135645097a538221678b7acdd1b1919c6e1b21"),
				},
			},
		},
		{
			QStringLiteral("whisper-small"),
			QStringLiteral("Whisper Small Multilingual (ggml-small.bin)"),
			AiModelCategory::Whisper,
			AiModelTier::Balanced,
			2.0,
			0.0,
			0,
			false,
			QStringLiteral("Markedly better Russian & noisy-audio accuracy than Base."),
			QStringLiteral("Заметно выше точность на русском языке и при фоновом шуме."),
			QStringLiteral("Deutlich höhere Genauigkeit bei Russisch, Deutsch & Nebengeräuschen."),
			{
				{
					QStringLiteral("ggml-small.bin"),
					QStringLiteral("https://huggingface.co/ggerganov/whisper.cpp/resolve/5359861c739e955e79d9a303bcbc70fb988958b1/ggml-small.bin"),
					487601967LL,
					QStringLiteral("1be3a9b2063867b937e64e2ec7483364a79917e157fa98c5d94b5c1fffea987b"),
				},
			},
		},
		{
			QStringLiteral("whisper-medium-q5"),
			QStringLiteral("Whisper Medium Q5_0 (ggml-medium-q5_0.bin)"),
			AiModelCategory::Whisper,
			AiModelTier::HighQuality,
			3.0,
			2.0,
			0,
			false,
			QStringLiteral("High-accuracy quantized Medium model for long lectures & calls."),
			QStringLiteral("Высокая точность Medium Q5 для длинных голосовых и созвонов."),
			QStringLiteral("Hochgenaues Medium-Q5-Modell für lange Sprachnachrichten."),
			{
				{
					QStringLiteral("ggml-medium-q5_0.bin"),
					QStringLiteral("https://huggingface.co/ggerganov/whisper.cpp/resolve/5359861c739e955e79d9a303bcbc70fb988958b1/ggml-medium-q5_0.bin"),
					539212467LL,
					QStringLiteral("19fea4b380c3a618ec4723c3eef2eb785ffba0d0538cf43f8f235e7b3b34220f"),
				},
			},
		},
		{
			QStringLiteral("whisper-large-v3-turbo"),
			QStringLiteral("Whisper Large-v3-Turbo Q5_0"),
			AiModelCategory::Whisper,
			AiModelTier::HighQuality,
			4.0,
			2.5,
			0,
			false,
			QStringLiteral("Top-tier multilingual Russian/English/German accuracy at fast speed."),
			QStringLiteral("Максимальная точность распознавания RU/EN/DE при высокой скорости."),
			QStringLiteral("Spitzengenauigkeit für RU/EN/DE bei hoher Geschwindigkeit."),
			{
				{
					QStringLiteral("ggml-large-v3-turbo-q5_0.bin"),
					QStringLiteral("https://huggingface.co/ggerganov/whisper.cpp/resolve/5359861c739e955e79d9a303bcbc70fb988958b1/ggml-large-v3-turbo-q5_0.bin"),
					574041195LL,
					QStringLiteral("394221709cd5ad1f40c46e6031ca61bce88931e6e088c188294c6d5a55ffa7e2"),
				},
			},
		},

		// ---- Smart Search (384-dim INT8 ONNX Embeddings + tokenizer.json) --
		{
			QStringLiteral("minilm-l6-default"),
			QStringLiteral("all-MiniLM-L6-v2 (384-dim Default Packaged)"),
			AiModelCategory::Embedding,
			AiModelTier::PackagedDefault,
			1.0,
			0.0,
			384,
			true,
			QStringLiteral("Bundled fast 384-dim semantic search model."),
			QStringLiteral("Встроенная быстрая 384-мерная модель семантического поиска."),
			QStringLiteral("Integriertes schnelles 384-Dim-Modell für semantische Suche."),
			{
				{ QStringLiteral("all-MiniLM-L6-v2.onnx"), QString(), 90405214LL, QString() },
			},
		},
		{
			QStringLiteral("e5-small-int8"),
			QStringLiteral("multilingual-e5-small INT8 (384-dim · RU/EN/DE)"),
			AiModelCategory::Embedding,
			AiModelTier::Balanced,
			1.5,
			0.0,
			384,
			false,
			QStringLiteral("Strong multilingual semantic search bundle (ONNX + tokenizer.json)."),
			QStringLiteral("Отличный мультиязычный поиск по смыслу на русском/английском."),
			QStringLiteral("Starkes mehrsprachiges semantisches Suchmodell (ONNX + Tokenizer)."),
			{
				{
					QStringLiteral("model_int8.onnx"),
					QStringLiteral("https://huggingface.co/Xenova/multilingual-e5-small/resolve/761b726dd34fb83930e26aab4e9ac3899aa1fa78/onnx/model_int8.onnx"),
					118054593LL,
					QStringLiteral("4d24e2bc01a447951524466ef533e52944bf48509e6552810bcee1a2711cb02c"),
				},
				{
					QStringLiteral("tokenizer.json"),
					QStringLiteral("https://huggingface.co/Xenova/multilingual-e5-small/resolve/761b726dd34fb83930e26aab4e9ac3899aa1fa78/tokenizer.json"),
					17082730LL,
					QStringLiteral("0b44a9d7b51c3c62626640cda0e2c2f70fdacdc25bbbd68038369d14ebdf4c39"),
				},
			},
		},
		{
			QStringLiteral("minilm-l12-int8"),
			QStringLiteral("paraphrase-multilingual-MiniLM-L12-v2 INT8 (384-dim)"),
			AiModelCategory::Embedding,
			AiModelTier::Balanced,
			1.5,
			0.0,
			384,
			false,
			QStringLiteral("50+ language paraphrase & cross-lingual chat search (384-dim)."),
			QStringLiteral("Поиск перефразированных сообщений на 50+ языках (384-dim)."),
			QStringLiteral("Paraphrasen- & mehrsprachige Suche in 50+ Sprachen (384-Dim)."),
			{
				{
					QStringLiteral("model_int8.onnx"),
					QStringLiteral("https://huggingface.co/Xenova/paraphrase-multilingual-MiniLM-L12-v2/resolve/2c4055b12046f11709e9df2c122e59ffbdc2f900/onnx/model_int8.onnx"),
					118054609LL,
					QStringLiteral("d6ea442ff6a891daefed7c83b2f596fc5dc66bf697e4d006236f64f34bbcf4c8"),
				},
				{
					QStringLiteral("tokenizer.json"),
					QStringLiteral("https://huggingface.co/Xenova/paraphrase-multilingual-MiniLM-L12-v2/resolve/2c4055b12046f11709e9df2c122e59ffbdc2f900/tokenizer.json"),
					17082913LL,
					QStringLiteral("b60b6b43406a48bf3638526314f3d232d97058bc93472ff2de930d43686fa441"),
				},
			},
		},
	};
	return kEntries;
}

const AiModelCatalogEntry *ModelCatalog::findById(const QString &id) {
	for (const auto &entry : curatedEntries()) {
		if (entry.id == id) {
			return &entry;
		}
	}
	return nullptr;
}

QString ModelCatalog::writableModelsDir() {
	const auto dir = SparkSettings::appDataDir() + QStringLiteral("/models");
	QDir().mkpath(dir);
	return dir;
}

QString ModelCatalog::packagedModelsDir() {
	return QCoreApplication::applicationDirPath()
		+ QStringLiteral("/spark_runtime/models");
}

QString ModelCatalog::transferIdFor(const QString &entryId) {
	return QStringLiteral("model:") + entryId;
}

QString ModelCatalog::resolveInstalledPrimaryPath(const AiModelCatalogEntry &entry) {
	if (entry.files.isEmpty()) {
		return {};
	}
	if (entry.isPackagedDefault) {
		const auto p = packagedModelsDir() + QLatin1Char('/') + entry.primaryFileName();
		if (QFileInfo::exists(p) && QFileInfo(p).isFile()) {
			return p;
		}
		if (entry.category == AiModelCategory::Llm) {
			const auto def = SparkSettings::defaultLlmModelPath();
			if (QFileInfo::exists(def) && QFileInfo(def).isFile()) {
				return def;
			}
		} else if (entry.category == AiModelCategory::Whisper) {
			const auto def = SparkSettings::defaultWhisperModelPath();
			if (QFileInfo::exists(def) && QFileInfo(def).isFile()) {
				return def;
			}
		} else if (entry.category == AiModelCategory::Embedding) {
			const auto def = SparkSettings::defaultEmbeddingModelPath();
			if (QFileInfo::exists(def) && QFileInfo(def).isFile()) {
				return def;
			}
		}
		return {};
	}

	// Verify ALL bundle files exist (critical for ONNX + tokenizer.json pairs).
	QString primary;
	for (int i = 0; i < entry.files.size(); ++i) {
		const auto target = TargetPathForFile(entry, entry.files[i]);
		const QFileInfo fi(target);
		if (!fi.exists() || !fi.isFile() || fi.size() <= 0) {
			return {};
		}
		if (i == 0) {
			primary = target;
		}
	}
	return primary;
}

bool ModelCatalog::isPackagedOnDisk(const AiModelCatalogEntry &entry) {
	if (!entry.isPackagedDefault) {
		return false;
	}
	const auto resolved = resolveInstalledPrimaryPath(entry);
	if (resolved.isEmpty()) {
		return false;
	}
	const auto pkg = packagedModelsDir() + QLatin1Char('/') + entry.primaryFileName();
	return PathsSame(resolved, pkg);
}

bool ModelCatalog::enqueueInstall(
		const AiModelCatalogEntry &entry,
		QString *outError) {
	if (entry.isPackagedDefault || entry.files.isEmpty()) {
		return false;
	}
	AssetInstallRequest req;
	req.id = transferIdFor(entry.id);
	req.displayName = entry.displayName;
	req.reserveFreeBytes = qint64(256) * 1024 * 1024;
	req.files.reserve(entry.files.size());

	for (const auto &f : entry.files) {
		AssetFileSpec spec;
		spec.url = f.url;
		spec.targetPath = TargetPathForFile(entry, f);
		spec.expectedSha256 = f.sha256;
		spec.expectedBytes = f.bytes;
		if (entry.category == AiModelCategory::Llm) {
			spec.magicValidator = &AssetInstaller::validateGgufMagic;
		} else if (entry.category == AiModelCategory::Embedding) {
			const auto fname = f.fileName;
			spec.magicValidator = [fname](const QByteArray &hdr, QString *err) {
				return AssetInstaller::validateOnnxOrJsonMagic(fname, hdr, err);
			};
		}
		req.files.push_back(std::move(spec));
	}
	return AssetInstaller::instance().enqueue(std::move(req), outError);
}

bool ModelCatalog::deleteInstalled(
		const AiModelCatalogEntry &entry,
		qint64 *outFreedBytes,
		QString *outError) {
	if (outFreedBytes) {
		*outFreedBytes = 0;
	}
	if (entry.isPackagedDefault) {
		if (outError) {
			*outError = Spark::Tr(
				"Packaged default models cannot be deleted.",
				"Встроенные модели по умолчанию нельзя удалить.",
				"Integrierte Standardmodelle können nicht gelöscht werden.");
		}
		return false;
	}
	qint64 freed = 0;
	bool anyRemoved = false;
	for (const auto &f : entry.files) {
		const auto path = TargetPathForFile(entry, f);
		QFileInfo fi(path);
		if (!fi.exists()) {
			continue;
		}
		const qint64 sz = fi.size();
		if (!QFile::remove(path)) {
			if (outError) {
				*outError = Spark::Tr(
					"Could not delete model file (currently in use).",
					"Не удалось удалить файл модели (занят).",
					"Modelldatei konnte nicht gelöscht werden (in Verwendung).");
			}
			return false;
		}
		freed += sz;
		anyRemoved = true;
	}
	if (entry.category == AiModelCategory::Embedding) {
		QDir(EmbeddingBundleDir(entry)).removeRecursively();
	}
	if (outFreedBytes) {
		*outFreedBytes = freed;
	}
	return anyRemoved;
}

QVector<CustomGgufEntry> ModelCatalog::customGgufEntries() {
	QVector<CustomGgufEntry> out;
	QFile f(ManifestPath());
	if (!f.open(QIODevice::ReadOnly)) {
		return out;
	}
	const auto doc = QJsonDocument::fromJson(f.readAll());
	if (!doc.isObject()) {
		return out;
	}
	for (const auto &val : doc.object().value(QStringLiteral("customGguf")).toArray()) {
		if (!val.isObject()) {
			continue;
		}
		const auto o = val.toObject();
		CustomGgufEntry item;
		item.id = o.value(QStringLiteral("id")).toString();
		item.displayName = o.value(QStringLiteral("displayName")).toString();
		item.filePath = o.value(QStringLiteral("filePath")).toString();
		item.sourceUrl = o.value(QStringLiteral("sourceUrl")).toString();
		item.bytes = o.value(QStringLiteral("bytes")).toInteger(0);
		if (!item.id.isEmpty() && !item.filePath.isEmpty() && QFileInfo::exists(item.filePath)) {
			out.push_back(std::move(item));
		}
	}
	return out;
}

bool ModelCatalog::importLocalCustomGguf(
		const QString &sourcePath,
		QString *outError) {
	const QFileInfo fi(sourcePath);
	if (!fi.exists() || !fi.isFile() || fi.size() < 16) {
		if (outError) {
			*outError = Spark::Tr(
				"Selected GGUF file does not exist or is empty.",
				"Выбранный файл GGUF не найден или пуст.",
				"Die ausgewählte GGUF-Datei existiert nicht oder ist leer.");
		}
		return false;
	}
	QFile f(sourcePath);
	if (!f.open(QIODevice::ReadOnly)) {
		if (outError) {
			*outError = Spark::Tr(
				"Could not read selected GGUF file.",
				"Не удалось прочитать файл GGUF.",
				"GGUF-Datei konnte nicht gelesen werden.");
		}
		return false;
	}
	const QByteArray hdr = f.read(16);
	f.close();
	if (!AssetInstaller::validateGgufMagic(hdr, outError)) {
		return false;
	}
	registerCompletedCustomGguf(
		fi.completeBaseName(),
		fi.absoluteFilePath(),
		QString());
	return true;
}

bool ModelCatalog::enqueueCustomGgufUrl(
		const QString &httpsUrl,
		const QString &displayName,
		QString *outTransferId,
		QString *outError) {
	if (!AssetInstaller::isSafeDownloadUrl(httpsUrl, outError)) {
		return false;
	}
	const QUrl parsed(httpsUrl.trimmed());
	auto fileName = AssetInstaller::sanitizeFileName(QFileInfo(parsed.path()).fileName());
	if (!fileName.endsWith(QStringLiteral(".gguf"), Qt::CaseInsensitive)) {
		fileName += QStringLiteral(".gguf");
	}
	const auto idHash = QString::fromLatin1(
		QCryptographicHash::hash(httpsUrl.toUtf8(), QCryptographicHash::Sha256)
			.toHex()
			.left(12));
	const auto transferId = QStringLiteral("custom-gguf:") + idHash;
	if (outTransferId) {
		*outTransferId = transferId;
	}

	const auto customDir = writableModelsDir() + QStringLiteral("/custom");
	QDir().mkpath(customDir);

	AssetInstallRequest req;
	req.id = transferId;
	req.displayName = displayName.trimmed().isEmpty() ? fileName : displayName.trimmed();
	req.reserveFreeBytes = qint64(256) * 1024 * 1024;
	AssetFileSpec spec;
	spec.url = httpsUrl.trimmed();
	spec.targetPath = customDir + QLatin1Char('/') + fileName;
	spec.magicValidator = &AssetInstaller::validateGgufMagic;
	req.files.push_back(std::move(spec));
	return AssetInstaller::instance().enqueue(std::move(req), outError);
}

void ModelCatalog::registerCompletedCustomGguf(
		const QString &displayName,
		const QString &targetPath,
		const QString &sourceUrl) {
	auto list = customGgufEntries();
	const QFileInfo fi(targetPath);
	const auto absPath = fi.absoluteFilePath();
	const auto id = QString::fromLatin1(
		QCryptographicHash::hash(absPath.toLower().toUtf8(), QCryptographicHash::Sha256)
			.toHex()
			.left(12));
	for (auto &item : list) {
		if (PathsSame(item.filePath, absPath)) {
			item.displayName = displayName.isEmpty() ? fi.completeBaseName() : displayName;
			item.bytes = fi.size();
			if (!sourceUrl.isEmpty()) {
				item.sourceUrl = sourceUrl;
			}
			SaveCustomManifest(list);
			return;
		}
	}
	CustomGgufEntry entry;
	entry.id = id;
	entry.displayName = displayName.isEmpty() ? fi.completeBaseName() : displayName;
	entry.filePath = absPath;
	entry.sourceUrl = sourceUrl;
	entry.bytes = fi.size();
	list.push_back(std::move(entry));
	SaveCustomManifest(list);
}

bool ModelCatalog::removeCustomGguf(
		const QString &id,
		bool deleteFileFromDisk,
		QString *outError) {
	auto list = customGgufEntries();
	for (int i = 0; i < list.size(); ++i) {
		if (list[i].id == id) {
			if (deleteFileFromDisk && QFileInfo::exists(list[i].filePath)) {
				const auto customDir = writableModelsDir() + QStringLiteral("/custom");
				if (QFileInfo(list[i].filePath).absolutePath().startsWith(
						QFileInfo(customDir).absoluteFilePath(),
						Qt::CaseInsensitive)) {
					if (!QFile::remove(list[i].filePath)) {
						if (outError) {
							*outError = Spark::Tr(
								"Could not delete custom GGUF file (in use).",
								"Не удалось удалить файл GGUF (занят).",
								"Eigene GGUF-Datei konnte nicht gelöscht werden.");
						}
						return false;
					}
				}
			}
			list.removeAt(i);
			SaveCustomManifest(list);
			return true;
		}
	}
	return true;
}

} // namespace Spark
