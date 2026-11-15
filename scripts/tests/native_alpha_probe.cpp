#include "spark/ai/spark_ai_engine.h"
#include "spark/ai/spark_embedding_engine.h"
#include "spark/ai/spark_hybrid_search.h"
#include "spark/plugins/spark_plugin_engine.h"
#include "spark/spark_host.h"
#include "spark/spark_settings.h"
#include "spark/storage/spark_database.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QDir>
#include <QtCore/QElapsedTimer>
#include <QtCore/QFile>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QThread>
#include <QtCore/QTimer>
#include <sqlite3.h>

#include <cmath>
#include <functional>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {

class FixtureHost final : public Spark::HostAdapter {
public:
	explicit FixtureHost(Spark::AccountId account) : _account(account) {}
	Spark::AccountId activeAccountId() const override { return _account; }
	Spark::PeerId activePeerId() const override { return 777; }
	Spark::TopicRootId activeTopicRootId() const override { return 0; }
	void runOnMain(Spark::Task task) override { _null.runOnMain(std::move(task)); }
	QWidget *mainWindow() override { return nullptr; }
	void showToast(const QString &) override {}
	void openMessage(Spark::PeerId, Spark::MsgId) override {}
	std::optional<Spark::MessageSnapshot> liveSnapshot(Spark::PeerId, Spark::MsgId) const override { return {}; }
	bool markItemDeleted(Spark::PeerId, Spark::MsgId, bool, Spark::TimeId) override { return false; }
	void requestItemRepaint(Spark::PeerId, Spark::MsgId) override {}
	bool injectDeletedItem(Spark::PeerId, Spark::TopicRootId, const Spark::DeletedRecord &) override { return false; }
	void showRevisionsBox(Spark::PeerId, Spark::MsgId) override {}
	void clearDeletedBadges() override {}
	QVector<Spark::MessageSnapshot> unreadSnapshots(Spark::PeerId, Spark::TopicRootId, int) const override { return {}; }
	Spark::MsgId serverReadInboxMaxId(Spark::PeerId, Spark::TopicRootId) const override { return 0; }
	int countMessagesAbove(Spark::PeerId, Spark::TopicRootId, Spark::MsgId) const override { return 0; }
	void applyLocalGhostReadTill(Spark::PeerId, Spark::TopicRootId, Spark::MsgId) override {}
	void setUnreadCount(Spark::PeerId, Spark::TopicRootId, int) override {}
	void sendReadHistory(Spark::PeerId, Spark::TopicRootId, Spark::MsgId) override {}
	void sendAccountUpdateStatus(bool) override {}
	void setStoryViewed(Spark::PeerId, Spark::StoryId) override {}
	void pushTranslationToken(const QString &) override {}
	void finishTranslation() override {}
	void setTranslationBarVisible(bool) override {}
	void setComposerText(const QString &text) override { _composer = text; }
	QString composerText() const override { return _composer; }
	void blurSensitiveChats(bool) override {}
	void setSparkMenusVisible(bool) override {}
	void setStreamerOverlaysVisible(bool) override {}

private:
	Spark::AccountId _account = 0;
	QString _composer;
	Spark::NullHostAdapter _null;

};

FixtureHost *A = nullptr;
FixtureHost *B = nullptr;

Spark::HostAdapter *Resolve(Spark::AccountId account) {
	return account == 101 ? A : account == 202 ? B : nullptr;
}

void Require(bool passed, const char *name) {
	if (!passed) {
		throw std::runtime_error(name);
	}
	std::cout << "PASS " << name << '\n';
}

bool Until(const std::function<bool()> &ready, int timeout = 30000) {
	QElapsedTimer clock;
	clock.start();
	while (!ready() && clock.elapsed() < timeout) {
		QCoreApplication::processEvents();
		QThread::msleep(10);
	}
	QCoreApplication::processEvents();
	return ready();
}

std::int64_t Count(const char *sql) {
	return Spark::Database::instance().withHandle<std::int64_t>([=](sqlite3 *db) {
		sqlite3_stmt *statement = nullptr;
		if (!db || sqlite3_prepare_v2(db, sql, -1, &statement, nullptr) != SQLITE_OK) {
			return std::int64_t(-1);
		}
		const auto result = sqlite3_step(statement) == SQLITE_ROW ? sqlite3_column_int64(statement, 0) : -1;
		sqlite3_finalize(statement);
		return std::int64_t(result);
	});
}

Spark::MessageSnapshot Message(Spark::AccountId account, Spark::PeerId peer, Spark::MsgId id, QString text) {
	Spark::MessageSnapshot result;
	result.accountId = account;
	result.peerId = peer;
	result.msgId = id;
	result.textPlain = std::move(text);
	return result;
}

}

int main(int argc, char **argv) {
	if (argc != 4) {
		std::cerr << "Usage: native-alpha-probe runtime-root isolated-profile synthetic-speech.wav\n";
		return 2;
	}
	qputenv("SPARK_PROFILE_DIR", QByteArray(argv[2]));
	QCoreApplication app(argc, argv);
	app.setApplicationName(QStringLiteral("SparkNativeProbe"));
	const auto runtime = QDir(QString::fromLocal8Bit(argv[1])).absolutePath();
	QDir().mkpath(QString::fromLocal8Bit(argv[2]));
	FixtureHost hostA(101);
	FixtureHost hostB(202);
	A = &hostA;
	B = &hostB;
	Spark::installHostResolver(&Resolve);
	Spark::installHostAdapter(&hostA);
	try {
		Require(&Spark::host(303) != &hostA && Spark::host(303).activeAccountId() == 0, "missing_account_does_not_fall_back");
		Spark::SparkSettings::setLlmModelPath(runtime + QStringLiteral("/models/Qwen2.5-0.5B-Instruct-Q4_K_M.gguf"));
		Spark::SparkSettings::setEmbeddingModelPath(runtime + QStringLiteral("/models/multilingual-e5-small-int8.onnx"));
		Spark::SparkSettings::setWhisperModelPath(runtime + QStringLiteral("/models/ggml-base.bin"));
		Spark::SparkSettings::setPythonHome(runtime + QStringLiteral("/python"));
		Spark::SparkSettings::setStreamerMode(false);
		Spark::StorageQueue::instance().prepareStart();
		Spark::StorageQueue::instance().start();
		Require(Spark::StorageQueue::instance().isMounted(), "native_sqlcipher_archive_mounted");
		Require(Spark::Database::instance().withHandle<bool>([](sqlite3 *db) {
			sqlite3_stmt *statement = nullptr;
			const auto ok = db && sqlite3_prepare_v2(db, "PRAGMA cipher_version;", -1, &statement, nullptr) == SQLITE_OK
				&& sqlite3_step(statement) == SQLITE_ROW && sqlite3_column_bytes(statement, 0) > 0;
			sqlite3_finalize(statement);
			return ok;
		}), "sqlcipher_provider_is_real");
		Spark::Ai::Engine::instance().start();
		Spark::SparkSettings::setSemanticSearchEnabled(false);
		Spark::Ai::Engine::instance().indexIncoming(Message(101, 777, 1, QStringLiteral("shared token own fixture")));
		for (int i = 1; i <= 100; ++i) {
			Spark::Ai::Engine::instance().indexIncoming(Message(202, 777, i, QStringLiteral("shared token foreign fixture")));
		}
		Require(Until([] { return Count("SELECT count(*) FROM spark_msg_index;") >= 101; }), "lexical_fixture_index_ready");
		QVector<Spark::SearchHit> found;
		QString searchError;
		auto searchDone = false;
		const auto lexical = Spark::Ai::Engine::instance().requestSearch(101, QStringLiteral("shared token"), 1, 0,
			[&](QVector<Spark::SearchHit> hits, QString error) { found = std::move(hits); searchError = std::move(error); searchDone = true; });
		Require(Until([&] { return searchDone; }), "async_lexical_completion");
		Require(searchError.isEmpty() && found.size() == 1 && found[0].accountId == 101, "account_filter_before_candidate_limit");
		Require(Spark::EmbeddingEngine::instance().loadModel(Spark::SparkSettings::embeddingModelPath()), "real_onnx_model_loaded");
		const auto tokens = Spark::EmbeddingEngine::instance().tokenize(QString::fromUtf8("query: Привет, мир!"));
		Require(!tokens.inputIds.empty() && tokens.inputIds.front() == 0 && tokens.inputIds.back() == 2, "native_xlmr_tokenizer_contract");
		const auto vector = Spark::EmbeddingEngine::instance().embed(QStringLiteral("passage: red fox in a winter forest"));
		const auto same = Spark::EmbeddingEngine::instance().embed(QStringLiteral("passage: red fox in a winter forest"));
		const auto other = Spark::EmbeddingEngine::instance().embed(QStringLiteral("passage: blue ocean and cargo ships"));
		Require(vector.size() == 384 && vector == same && vector != other, "real_model_embedding_consistency_not_hash_fallback");
		Spark::SparkSettings::setSemanticSearchEnabled(true);
		Spark::Ai::Engine::instance().indexIncoming(Message(101, 888, 1000, QStringLiteral("red fox in a winter forest")));
		Spark::Ai::Engine::instance().indexIncoming(Message(202, 888, 1000, QStringLiteral("blue ocean and cargo ships")));
		Require(Until([] { return Count("SELECT count(*) FROM spark_msg_vec_accounts;") >= 2; }), "account_partitioned_vector_index_ready");
		searchDone = false;
		const auto semantic = Spark::Ai::Engine::instance().requestSearch(101, QStringLiteral("fox winter forest"), 5, 888,
			[&](QVector<Spark::SearchHit> hits, QString error) { found = std::move(hits); searchError = std::move(error); searchDone = true; });
		Require(Until([&] { return searchDone; }), "async_hybrid_completion");
		Require(searchError.isEmpty() && !found.empty() && found[0].accountId == 101 && found[0].peerId == 888
			&& found[0].source == Spark::SearchSource::Semantic, "native_semantic_search_is_account_scoped");
		QElapsedTimer ticks;
		ticks.start();
		auto tickCount = 0;
		auto lastTick = qint64(0);
		auto maxGap = qint64(0);
		QTimer timer;
		timer.setInterval(10);
		QObject::connect(&timer, &QTimer::timeout, &app, [&] {
			const auto now = ticks.elapsed();
			maxGap = (std::max)(maxGap, now - lastTick);
			lastTick = now;
			++tickCount;
		});
		timer.start();
		auto rewriteDone = false;
		QString rewritten;
		QString rewriteError;
		const auto rewrite = Spark::Ai::Engine::instance().requestRewrite(101, QStringLiteral("This are a short synthetic test."),
			QStringLiteral("clear and grammatical"), [&](QString text, QString error) {
				rewritten = std::move(text); rewriteError = std::move(error); rewriteDone = true;
			});
		Require(Until([&] { return rewriteDone; }, 180000), "real_qwen_async_rewrite_completed");
		Require(rewriteError.isEmpty() && !rewritten.isEmpty(), "real_qwen_output_available");
		Require(tickCount > 2 && maxGap < 1000, "qt_event_loop_remains_responsive");
		auto cancelledCallback = false;
		const auto cancelled = Spark::Ai::Engine::instance().requestTranslation(101, QStringLiteral("Hello world"), QStringLiteral("Russian"),
			[&](QString, QString) { cancelledCallback = true; });
		Spark::Ai::Engine::cancel(cancelled);
		QElapsedTimer settle;
		settle.start();
		Until([&] { return settle.elapsed() > 1000; }, 2000);
		Require(!cancelledCallback, "cancelled_request_has_no_ui_completion");
		auto speechDone = false;
		QString transcript;
		QString speechError;
		const auto speech = Spark::Ai::Engine::instance().requestTranscription(101, QString::fromLocal8Bit(argv[3]),
			[&](QString text, QString error) { transcript = std::move(text); speechError = std::move(error); speechDone = true; });
		Require(Until([&] { return speechDone; }, 180000), "local_whisper_async_completed");
		Require(speechError.isEmpty() && !transcript.isEmpty(), "synthetic_voice_transcribed_by_real_whisper");
		timer.stop();
		Spark::StorageQueue::instance().flush();
		QFile db(Spark::SparkSettings::databasePath());
		Require(db.open(QIODevice::ReadOnly), "encrypted_archive_fixture_readable_for_inspection");
		const auto bytes = db.readAll();
		Require(!bytes.contains("shared token own fixture") && !bytes.startsWith("SQLite format 3"), "native_archive_and_fts_not_plaintext");
		Spark::Ai::Engine::instance().stop();
		Spark::StorageQueue::instance().stop();
		Spark::clearHostResolver();
		Spark::installHostAdapter(nullptr);
		std::cout << "NATIVE_BACKEND_PROBE_PASS no_real_login no_production_account\n";
		return 0;
	} catch (const std::exception &error) {
		std::cerr << "NATIVE_BACKEND_PROBE_FAIL " << error.what() << '\n';
		Spark::Ai::Engine::instance().stop();
		Spark::StorageQueue::instance().stop();
		return 1;
	}
}
