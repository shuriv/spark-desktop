// Spark Desktop - Module D.3: ONNX Runtime INT8 embeddings for semantic search.
//
// The model is multilingual-e5-small / bge-small (384 hidden dims) exported to
// an INT8-quantized ONNX graph. WordPiece tokenization is driven by a sibling
// vocab.txt; when no vocab is shipped we fall back to a deterministic hash
// tokenizer. Mean pooling (attention-mask weighted), L2 normalization and int8
// quantization produce exactly kEmbeddingDimensions (384) signed bytes that
// feed sqlite-vec vec0's `embedding int8[384] distance_metric=cosine`.
//
// Every Ort::Session::Run happens on a dedicated Spark::AsyncQueue worker.
#pragma once

#include "spark/spark_async.h"
#include "spark/spark_types.h"

#include <QtCore/QString>
#include <QtCore/QStringList>
#include <QtCore/QVector>

#include <cstdint>
#include <memory>
#include <vector>

namespace Spark {

class EmbeddingEngine final {
public:
	// BERT-style model input triple, padded to a common length for batching.
	struct Tokenized {
		std::vector<std::int64_t> inputIds;
		std::vector<std::int64_t> attentionMask;
		std::vector<std::int64_t> tokenTypeIds;
	};

	static EmbeddingEngine &instance();

	[[nodiscard]] bool loadModel(const QString &path = QString());
	void unload();
	[[nodiscard]] bool ready() const;
	[[nodiscard]] QString loadedModelPath() const;

	[[nodiscard]] Embedding embed(const QString &text);
	[[nodiscard]] QVector<Embedding> embedBatch(const QStringList &texts);

	// Pure tokenizer (no ORT session required) - deterministic in every build.
	[[nodiscard]] Tokenized tokenize(const QString &text) const;

private:
	EmbeddingEngine();
	~EmbeddingEngine();
	EmbeddingEngine(const EmbeddingEngine &) = delete;
	EmbeddingEngine &operator=(const EmbeddingEngine &) = delete;

	struct Impl;
	std::unique_ptr<Impl> _impl;

	// Executed only on Impl::worker.
	[[nodiscard]] Embedding compute(const QString &text);
	[[nodiscard]] QVector<Embedding> computeBatch(const QStringList &texts);
};

} // namespace Spark
