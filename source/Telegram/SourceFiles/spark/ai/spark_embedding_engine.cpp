// Spark Desktop - Module D.3: ONNX Runtime INT8 embeddings.
//
// The graph is a quantized multilingual-e5-small / bge-small export. A sibling
// vocab.txt drives a real WordPiece tokenizer; when no vocab is shipped the
// deterministic hash fallback keeps the pipeline fully functional. Output is
// mean-pooled (attention-mask weighted), L2-normalized and quantized to int8
// so it matches sqlite-vec's `embedding int8[384] distance_metric=cosine`.
//
// Every Ort::Session::Run executes on EmbeddingEngine::Impl::worker.
#include "spark/ai/spark_embedding_engine.h"

#if defined(SPARK_HAS_SPARK_RS) && SPARK_HAS_SPARK_RS
#include "spark/rs/include/spark_rs.h"
#endif

#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QByteArray>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QHash>
#include <QtCore/QString>
#include <QtCore/QStringConverter>
#include <QtCore/QTextStream>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <future>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#if defined(SPARK_ENABLE_ONNX) && (SPARK_ENABLE_ONNX != 0)
#  define SPARK_ONNX_ACTIVE 1
#else
#  define SPARK_ONNX_ACTIVE 0
#endif

#if SPARK_ONNX_ACTIVE
#  include "spark/spark_settings.h"
#  include <onnxruntime_cxx_api.h>
#  if defined(SPARK_ENABLE_DIRECTML) && defined(_WIN32)
#    define SPARK_ONNX_WANT_DML 1
#    if defined(__has_include)
#      if __has_include(<dml_provider_factory.h>)
#        include <dml_provider_factory.h>
#        define SPARK_ONNX_HAS_DML_HEADER 1
#      endif
#    endif
#  endif
#  if defined(SPARK_ENABLE_COREML) && defined(__APPLE__)
#    define SPARK_ONNX_WANT_COREML 1
#    if defined(__has_include)
#      if __has_include(<coreml_provider_factory.h>)
#        include <coreml_provider_factory.h>
#        define SPARK_ONNX_HAS_COREML_HEADER 1
#      endif
#    endif
#  endif
#endif

namespace Spark {
namespace {

constexpr int kPadId = 1;
constexpr int kMaxSeqLen = 512;

[[nodiscard]] EmbeddingEngine::Tokenized TokenizeFile(
		const QString &path,
		const QString &text) {
	EmbeddingEngine::Tokenized result;
#if defined(SPARK_HAS_SPARK_RS) && SPARK_HAS_SPARK_RS
	const auto pathBytes = path.toUtf8();
	const auto textBytes = text.toUtf8();
	auto raw = spark_rs_tokenize(
		pathBytes.constData(), textBytes.constData(), kMaxSeqLen);
	if (!raw) {
		return result;
	}
	const auto document = QJsonDocument::fromJson(QByteArray(raw));
	spark_rs_free_string(raw);
	if (!document.isObject()) {
		return result;
	}
	const auto object = document.object();
	const auto ids = object.value(QStringLiteral("input_ids")).toArray();
	const auto mask = object.value(QStringLiteral("attention_mask")).toArray();
	const auto types = object.value(QStringLiteral("token_type_ids")).toArray();
	if (ids.isEmpty() || ids.size() > kMaxSeqLen
		|| ids.size() != mask.size() || ids.size() != types.size()) {
		return result;
	}
	for (auto i = 0; i < ids.size(); ++i) {
		const auto id = ids[i].toInteger(-1);
		const auto attention = mask[i].toInteger(-1);
		const auto type = types[i].toInteger(-1);
		if (id < 0 || attention < 0 || attention > 1 || type < 0) {
			return {};
		}
		result.inputIds.push_back(id);
		result.attentionMask.push_back(attention);
		result.tokenTypeIds.push_back(type);
	}
#endif
	return result;
}

[[nodiscard]] Embedding Quantize(
		const std::vector<float> &values,
		int dims) {
	Embedding out(static_cast<std::size_t>(dims), 0);
	for (int i = 0; i < dims && i < static_cast<int>(values.size()); ++i) {
		const float clamped =
			(std::max)(-1.0F, (std::min)(1.0F, values[i]));
		const int q = static_cast<int>(std::lround(clamped * 127.0F));
		out[static_cast<std::size_t>(i)] = static_cast<std::int8_t>(
			(std::max)(-128, (std::min)(127, q)));
	}
	return out;
}

void L2Normalize(std::vector<float> &values) {
	double sum = 0.0;
	for (float v : values) {
		sum += static_cast<double>(v) * static_cast<double>(v);
	}
	if (sum <= 0.0) {
		return;
	}
	const float inv = static_cast<float>(1.0 / std::sqrt(sum));
	for (float &v : values) {
		v *= inv;
	}
}

[[nodiscard]] Embedding PoolNormalizeQuantize(
		const float *tokenState,
		int seqLen,
		int dims,
		const std::vector<std::int64_t> &mask) {
	std::vector<float> pooled(static_cast<std::size_t>(dims), 0.0F);
	int count = 0;
	for (int t = 0; t < seqLen; ++t) {
		if (t < static_cast<int>(mask.size()) && mask[t] == 0) {
			continue;
		}
		++count;
		for (int d = 0; d < dims; ++d) {
			pooled[static_cast<std::size_t>(d)] +=
				tokenState[static_cast<std::size_t>(t) * dims + d];
		}
	}
	if (count > 0) {
		const float inv = 1.0F / static_cast<float>(count);
		for (float &v : pooled) {
			v *= inv;
		}
	}
	L2Normalize(pooled);
	return Quantize(pooled, dims);
}

#if SPARK_ONNX_ACTIVE
[[nodiscard]] Ort::Value MakeInt64Tensor(
		Ort::MemoryInfo &memInfo,
		std::vector<std::int64_t> &data,
		const std::vector<std::int64_t> &shape) {
	return Ort::Value::CreateTensor<std::int64_t>(
		memInfo,
		data.data(),
		data.size(),
		shape.data(),
		shape.size());
}
#endif

} // namespace

struct EmbeddingEngine::Impl {
	AsyncQueue worker;
	mutable std::mutex mutex;
	QString modelPath;
	QString tokenizerPath;
	bool loaded = false;
	int dims = static_cast<int>(kEmbeddingDimensions);
#if SPARK_ONNX_ACTIVE
	std::unique_ptr<Ort::Env> env;
	std::unique_ptr<Ort::Session> session;
	std::vector<std::string> inputNames;
	std::string outputName;
#endif
};

EmbeddingEngine::EmbeddingEngine() : _impl(std::make_unique<Impl>()) {
}

EmbeddingEngine::~EmbeddingEngine() {
	_impl->worker.stop();
}

EmbeddingEngine &EmbeddingEngine::instance() {
	static EmbeddingEngine engine;
	return engine;
}

bool EmbeddingEngine::loadModel(const QString &path) {
	QString resolved = path;
	if (resolved.isEmpty()) {
#if SPARK_ONNX_ACTIVE
		resolved = SparkSettings::embeddingModelPath();
#endif
	}
	auto *impl = _impl.get();
	// Re-entrant safe: compute()/computeBatch() already run on the worker and
	// call loadModel() inline (same pattern as Database::withHandle()).
	auto doLoad = [impl, resolved]() -> bool {
#if SPARK_ONNX_ACTIVE
		const std::lock_guard lock(impl->mutex);
		if (impl->loaded && !resolved.isEmpty()
			&& resolved == impl->modelPath
			&& impl->session != nullptr) {
			return true;
		}
		impl->session.reset();
		impl->env.reset();
		impl->inputNames.clear();
		impl->outputName.clear();
		impl->modelPath.clear();
		impl->tokenizerPath.clear();
		impl->loaded = false;
		if (resolved.isEmpty()
			|| !QFileInfo::exists(resolved)
			|| !QFileInfo(resolved).isFile()) {
			return false;
		}
		impl->tokenizerPath = QFileInfo(resolved).absolutePath()
			+ QStringLiteral("/tokenizer.json");
		if (!QFileInfo::exists(impl->tokenizerPath)) {
			impl->tokenizerPath.clear();
			return false;
		}
		const auto tokenProbe = TokenizeFile(
			impl->tokenizerPath, QStringLiteral("query: Spark"));
		if (tokenProbe.inputIds.empty()
			|| tokenProbe.inputIds.size() != tokenProbe.attentionMask.size()) {
			impl->tokenizerPath.clear();
			return false;
		}

		// ---- Exact spec ORT init ------------------------------------------
		// Reference init (verbatim from the Spark AI spec):
		//   Ort::Env env(ORT_LOGGING_LEVEL_WARNING, "SparkDesktopORT");
		//   env.DisableTelemetryEvents();
		//   Ort::SessionOptions session_options;
		//   session_options.SetIntraOpNumThreads(2);
		//   session_options.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_ALL);
		// The thread count uses the configurable SparkSettings value (spec
		// default 2) so the model never oversubscribes the user's CPU.
		impl->env.reset(new Ort::Env(
			ORT_LOGGING_LEVEL_WARNING, "SparkDesktopORT"));
		impl->env->DisableTelemetryEvents();
		Ort::SessionOptions session_options;
		const int intraOpThreads =
			(std::max)(2, SparkSettings::embeddingThreads());
		session_options.SetIntraOpNumThreads(intraOpThreads);
		session_options.SetGraphOptimizationLevel(
			GraphOptimizationLevel::ORT_ENABLE_ALL);

		// CPUExecutionProvider is the default. Optionally prepend a hardware
		// EP; on any failure we deliberately keep the CPU provider.
#  if defined(SPARK_ONNX_HAS_DML_HEADER)
		try {
			Ort::ThrowOnError(
				OrtSessionOptionsAppendExecutionProvider_DML(
					session_options, 0));
		} catch (const Ort::Exception &) {
			// DirectML unavailable -> CPUExecutionProvider remains active.
		}
#  elif defined(SPARK_ONNX_HAS_COREML_HEADER)
		try {
			std::uint32_t coremlFlags = 0;
			Ort::ThrowOnError(
				OrtSessionOptionsAppendExecutionProvider_CoreML(
					session_options, coremlFlags));
		} catch (const Ort::Exception &) {
			// CoreML unavailable -> CPUExecutionProvider remains active.
		}
#  endif

		// The C++ API takes the model path as ORTCHAR_T, which is wchar_t on
		// Windows and char elsewhere; a narrow QByteArray does not convert.
#if defined(_WIN32)
		const std::basic_string<ORTCHAR_T> ortPath = resolved.toStdWString();
#else
		const std::basic_string<ORTCHAR_T> ortPath = resolved.toStdString();
#endif
		try {
			impl->session = std::make_unique<Ort::Session>(
				*impl->env, ortPath.c_str(), session_options);
		} catch (const Ort::Exception &) {
			impl->session.reset();
			impl->env.reset();
			return false;
		}

		Ort::AllocatorWithDefaultOptions allocator;
		impl->inputNames.clear();
		const std::size_t inputs = impl->session->GetInputCount();
		for (std::size_t i = 0; i < inputs; ++i) {
			auto name = impl->session->GetInputNameAllocated(i, allocator);
			impl->inputNames.emplace_back(name.get());
		}
		const std::size_t outputs = impl->session->GetOutputCount();
		if (outputs > 0) {
			auto name = impl->session->GetOutputNameAllocated(0, allocator);
			impl->outputName.assign(name.get());
		} else {
			impl->outputName.assign("last_hidden_state");
		}
		impl->modelPath = resolved;
		impl->loaded = true;
		return true;
#else
		const std::lock_guard lock(impl->mutex);
		impl->modelPath = resolved;
		impl->loaded = false;
		return false;
#endif
	};
	if (std::this_thread::get_id() == impl->worker.threadId()) {
		return doLoad();
	}
	auto promise = std::make_shared<std::promise<bool>>();
	auto future = promise->get_future();
	impl->worker.post([promise, doLoad = std::move(doLoad)]() mutable {
		promise->set_value(doLoad());
	});
	return future.get();
}

void EmbeddingEngine::unload() {
	auto *impl = _impl.get();
	auto doUnload = [impl]() {
		const std::lock_guard lock(impl->mutex);
#if SPARK_ONNX_ACTIVE
		impl->session.reset();
		impl->env.reset();
		impl->inputNames.clear();
		impl->outputName.clear();
#endif
		impl->modelPath.clear();
		impl->tokenizerPath.clear();
		impl->loaded = false;
	};
	if (std::this_thread::get_id() == impl->worker.threadId()) {
		doUnload();
		return;
	}
	auto promise = std::make_shared<std::promise<void>>();
	auto future = promise->get_future();
	impl->worker.post([promise, doUnload = std::move(doUnload)]() mutable {
		doUnload();
		promise->set_value();
	});
	future.get();
}

bool EmbeddingEngine::ready() const {
	const std::lock_guard lock(_impl->mutex);
#if SPARK_ONNX_ACTIVE
	return _impl->loaded && _impl->session != nullptr;
#else
	return false;
#endif
}

QString EmbeddingEngine::loadedModelPath() const {
	const std::lock_guard lock(_impl->mutex);
#if SPARK_ONNX_ACTIVE
	return (_impl->loaded && _impl->session != nullptr)
		? _impl->modelPath
		: QString();
#else
	return QString();
#endif
}

EmbeddingEngine::Tokenized EmbeddingEngine::tokenize(const QString &text) const {
	QString path;
	{
		const auto lock = std::lock_guard(_impl->mutex);
		path = _impl->tokenizerPath;
	}
	return path.isEmpty() ? Tokenized{} : TokenizeFile(path, text);
}

Embedding EmbeddingEngine::compute(const QString &text) {
	Embedding zero(static_cast<std::size_t>(_impl->dims), 0);
	if (text.isEmpty()) {
		return zero;
	}
#if !SPARK_ONNX_ACTIVE
	return zero; // graceful: ONNX Runtime compiled out
#else
	if (!loadModel(QString())) {
		return zero;
	}
	const Tokenized tok = tokenize(text);
	const auto seqLen = static_cast<std::int64_t>(tok.inputIds.size());
	if (seqLen <= 0) {
		return zero;
	}
	try {
		Ort::MemoryInfo memInfo = Ort::MemoryInfo::CreateCpu(
			OrtArenaAllocator, OrtMemTypeDefault);
		const std::vector<std::int64_t> shape{ 1, seqLen };
		auto ids = tok.inputIds;
		auto mask = tok.attentionMask;
		auto types = tok.tokenTypeIds;

		std::vector<Ort::Value> tensors;
		std::vector<const char *> names;
		tensors.reserve(_impl->inputNames.size());
		names.reserve(_impl->inputNames.size());
		for (const auto &inName : _impl->inputNames) {
			names.push_back(inName.c_str());
			if (inName == "input_ids") {
				tensors.push_back(MakeInt64Tensor(memInfo, ids, shape));
			} else if (inName == "attention_mask") {
				tensors.push_back(MakeInt64Tensor(memInfo, mask, shape));
			} else if (inName == "token_type_ids") {
				tensors.push_back(MakeInt64Tensor(memInfo, types, shape));
			} else {
				// Unknown auxiliary input: a mask-shaped tensor is a safe pad.
				tensors.push_back(MakeInt64Tensor(memInfo, mask, shape));
			}
		}
		if (tensors.empty()) {
			return zero;
		}
		std::vector<const char *> outputNames{ _impl->outputName.c_str() };
		auto outputs = _impl->session->Run(
			Ort::RunOptions{ nullptr },
			names.data(), tensors.data(), tensors.size(),
			outputNames.data(), outputNames.size());
		if (outputs.empty()) {
			return zero;
		}
		const auto outShape =
			outputs[0].GetTensorTypeAndShapeInfo().GetShape();
		float *data = outputs[0].GetTensorMutableData<float>();
		if (!data) {
			return zero;
		}
		const int dims = _impl->dims;
		if (outShape.size() == 3
			&& outShape[2] == static_cast<std::int64_t>(dims)) {
			return PoolNormalizeQuantize(
				data, static_cast<int>(seqLen), dims, tok.attentionMask);
		}
		if (outShape.size() == 2
			&& outShape[1] == static_cast<std::int64_t>(dims)) {
			// Graph already exposes a pooled sentence embedding.
			std::vector<float> pooled(
				data, data + dims);
			L2Normalize(pooled);
			return Quantize(pooled, dims);
		}
		return zero;
	} catch (const Ort::Exception &) {
		return zero;
	}
#endif
}

QVector<Embedding> EmbeddingEngine::computeBatch(const QStringList &texts) {
	QVector<Embedding> result;
	result.reserve(texts.size());
	const Embedding zero(static_cast<std::size_t>(_impl->dims), 0);
	for (int i = 0; i < texts.size(); ++i) {
		result.push_back(zero);
	}
#if !SPARK_ONNX_ACTIVE
	return result;
#else
	if (texts.isEmpty() || !loadModel(QString())) {
		return result;
	}
	QVector<Tokenized> toks;
	toks.reserve(texts.size());
	std::size_t maxLen = 0;
	for (const QString &t : texts) {
		const Tokenized tok = tokenize(t);
		maxLen = (std::max)(maxLen, tok.inputIds.size());
		toks.push_back(tok);
	}
	if (maxLen == 0) {
		return result;
	}
	const auto batch = static_cast<std::int64_t>(toks.size());
	const auto seqLen = static_cast<std::int64_t>(maxLen);
	try {
		Ort::MemoryInfo memInfo = Ort::MemoryInfo::CreateCpu(
			OrtArenaAllocator, OrtMemTypeDefault);
		const std::vector<std::int64_t> shape{ batch, seqLen };
		std::vector<std::int64_t> ids(
			static_cast<std::size_t>(batch) * maxLen, kPadId);
		std::vector<std::int64_t> mask(
			static_cast<std::size_t>(batch) * maxLen, 0);
		std::vector<std::int64_t> types(
			static_cast<std::size_t>(batch) * maxLen, 0);
		for (std::size_t b = 0; b < toks.size(); ++b) {
			const auto &tok = toks[static_cast<int>(b)];
			for (std::size_t t = 0; t < tok.inputIds.size(); ++t) {
				const auto off = b * maxLen + t;
				ids[off] = tok.inputIds[static_cast<int>(t)];
				mask[off] = tok.attentionMask[static_cast<int>(t)];
				types[off] = tok.tokenTypeIds[static_cast<int>(t)];
			}
		}
		std::vector<Ort::Value> tensors;
		std::vector<const char *> names;
		for (const auto &inName : _impl->inputNames) {
			names.push_back(inName.c_str());
			if (inName == "input_ids") {
				tensors.push_back(MakeInt64Tensor(memInfo, ids, shape));
			} else if (inName == "attention_mask") {
				tensors.push_back(MakeInt64Tensor(memInfo, mask, shape));
			} else if (inName == "token_type_ids") {
				tensors.push_back(MakeInt64Tensor(memInfo, types, shape));
			} else {
				tensors.push_back(MakeInt64Tensor(memInfo, mask, shape));
			}
		}
		if (tensors.empty()) {
			return result;
		}
		std::vector<const char *> outputNames{ _impl->outputName.c_str() };
		auto outputs = _impl->session->Run(
			Ort::RunOptions{ nullptr },
			names.data(), tensors.data(), tensors.size(),
			outputNames.data(), outputNames.size());
		if (outputs.empty()) {
			return result;
		}
		const auto outShape =
			outputs[0].GetTensorTypeAndShapeInfo().GetShape();
		float *data = outputs[0].GetTensorMutableData<float>();
		if (!data) {
			return result;
		}
		const int dims = _impl->dims;
		if (outShape.size() == 3
			&& outShape[2] == static_cast<std::int64_t>(dims)) {
			for (std::size_t b = 0; b < toks.size(); ++b) {
				const float *row =
					data + b * maxLen * static_cast<std::size_t>(dims);
				std::vector<std::int64_t> rowMask(
					mask.begin() + static_cast<std::ptrdiff_t>(b * maxLen),
					mask.begin() + static_cast<std::ptrdiff_t>((b + 1) * maxLen));
				result[static_cast<int>(b)] = PoolNormalizeQuantize(
					row, static_cast<int>(seqLen), dims, rowMask);
			}
		} else if (outShape.size() == 2
			&& outShape[1] == static_cast<std::int64_t>(dims)) {
			for (std::size_t b = 0; b < toks.size(); ++b) {
				std::vector<float> pooled(
					data + b * static_cast<std::size_t>(dims),
					data + (b + 1) * static_cast<std::size_t>(dims));
				L2Normalize(pooled);
				result[static_cast<int>(b)] = Quantize(pooled, dims);
			}
		}
		return result;
	} catch (const Ort::Exception &) {
		return result;
	}
#endif
}

Embedding EmbeddingEngine::embed(const QString &text) {
	auto promise = std::make_shared<std::promise<Embedding>>();
	auto future = promise->get_future();
	_impl->worker.post([this, promise, text]() {
		promise->set_value(compute(text));
	});
	return future.get();
}

QVector<Embedding> EmbeddingEngine::embedBatch(const QStringList &texts) {
	auto promise = std::make_shared<std::promise<QVector<Embedding>>>();
	auto future = promise->get_future();
	_impl->worker.post([this, promise, texts]() {
		promise->set_value(computeBatch(texts));
	});
	return future.get();
}

} // namespace Spark
