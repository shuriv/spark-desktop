#pragma once

#include "spark/spark_async.h"
#include "spark/spark_types.h"

#include <QtCore/QByteArray>
#include <QtCore/QString>
#include <QtCore/QVector>

#include <atomic>
#include <functional>
#include <memory>

namespace Spark::Ai {

struct Request {
	AccountId accountId = 0;
	std::atomic<bool> cancelled{ false };
};

using RequestHandle = std::shared_ptr<Request>;
using TextDone = std::function<void(QString, QString)>;
using TokenDone = std::function<void(QString)>;
using SearchDone = std::function<void(QVector<SearchHit>, QString)>;

class Engine final {
public:
	static Engine &instance();
	void start();
	void stop();
	[[nodiscard]] bool running() const noexcept;
	void cancelAccount(AccountId accountId);
	void cancelAll();
	static void cancel(const RequestHandle &request);

	[[nodiscard]] RequestHandle requestTranslation(
		AccountId accountId, QString text, QString targetLanguage,
		TextDone done, TokenDone token = {});
	[[nodiscard]] RequestHandle requestRewrite(
		AccountId accountId, QString text, QString tone,
		TextDone done, TokenDone token = {});
	[[nodiscard]] RequestHandle requestDigest(
		AccountId accountId, QVector<MessageSnapshot> unread, int maxMessages,
		TextDone done, TokenDone token = {});
	[[nodiscard]] RequestHandle requestPrompt(
		AccountId accountId, QString systemPrompt, QString userPrompt,
		TextDone done, TokenDone token = {});
	[[nodiscard]] RequestHandle requestTranscription(
		AccountId accountId, QString mediaPath, TextDone done);
	[[nodiscard]] RequestHandle requestTranscriptionBytes(
		AccountId accountId, QByteArray audioBytes, QString extensionHint,
		TextDone done);
	[[nodiscard]] RequestHandle requestSearch(
		AccountId accountId, QString query, int limit, PeerId peerFilter,
		SearchDone done);
	void indexIncoming(const MessageSnapshot &snapshot);

private:
	Engine();
	~Engine();
	Engine(const Engine &) = delete;
	Engine &operator=(const Engine &) = delete;
	[[nodiscard]] RequestHandle beginRequest(AccountId accountId);

	struct Impl;
	std::unique_ptr<Impl> _impl;

};

}
