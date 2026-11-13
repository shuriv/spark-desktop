#include "spark/spark_host.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QThread>

#include <algorithm>
#include <atomic>
#include <mutex>
#include <unordered_map>

#if defined(SPARK_DESKTOP_BUILD)
#include <crl/crl_on_main.h>
#include "spark/spark_host_adapter.h"
#endif

namespace Spark {
namespace {

NullHostAdapter NullAdapter;

// The installer-provided resolver answers with the adapter of exactly one
// account. It is the only account-isolated path, so the registry treats its
// answer as authoritative and never substitutes another account.
std::mutex ResolverMutex;
HostResolver Resolver = nullptr;

// The active-UI registration: a single adapter for the window the user is
// working in. It exists for the standalone harness and for Spark code that
// runs before any account-specific adapter is installed. The registry holds a
// borrowed pointer, so the installer owns and must release it.
std::atomic<HostAdapter *> Installed{ nullptr };

[[nodiscard]] HostResolver CurrentResolver() {
	const auto guard = std::lock_guard(ResolverMutex);
	return Resolver;
}

// Runs on the calling thread only when a live Qt event loop owns the main
// thread. A worker thread, or a process without a QCoreApplication, must never
// execute GUI work inline - that is exactly the "deadlock or crash a worker"
// case the null host has to avoid.
[[nodiscard]] bool IsRunningOnMainThread() {
	const auto *app = QCoreApplication::instance();
	return app && (QThread::currentThread() == app->thread());
}

} // namespace

void installHostResolver(HostResolver resolver) {
	const auto guard = std::lock_guard(ResolverMutex);
	Resolver = resolver;
}

void clearHostResolver() {
	const auto guard = std::lock_guard(ResolverMutex);
	Resolver = nullptr;
}

void installHostAdapter(HostAdapter *adapter) {
	Installed.store(adapter, std::memory_order_release);
}

HostAdapter &host() {
#if defined(SPARK_DESKTOP_BUILD)
	if (auto *adapter = activeDesktopHost()) {
		return *adapter;
	}
#else
	if (auto *adapter = Installed.load(std::memory_order_acquire)) {
		return *adapter;
	}
#endif
	return NullAdapter;
}

HostAdapter &host(AccountId accountId) {
	// Account isolation: answer with this account's own adapter, or with the
	// inert NullHostAdapter when that account is not installed or is detached.
	// Falling back to the active account here would let a privacy action run
	// against the wrong account, so it is deliberately not done.
	if (const auto resolver = CurrentResolver()) {
		if (auto *adapter = resolver(accountId)) {
			return *adapter;
		}
	}
	return NullAdapter;
}

bool hasHost() {
#if defined(SPARK_DESKTOP_BUILD)
	return activeDesktopHost() != nullptr;
#else
	return Installed.load(std::memory_order_acquire) != nullptr;
#endif
}

bool hasHost(AccountId accountId) {
	// Deliberately unlike hasHost(): it never reports the active window as
	// satisfying a request for a specific account.
	const auto resolver = CurrentResolver();
	return resolver && resolver(accountId) != nullptr;
}

AccountId NullHostAdapter::activeAccountId() const {
	return 0;
}

PeerId NullHostAdapter::activePeerId() const {
	return 0;
}

TopicRootId NullHostAdapter::activeTopicRootId() const {
	return kNoTopic;
}

void NullHostAdapter::runOnMain(Task task) {
	if (!task) {
		return;
	}
	// A caller already on the GUI thread runs inline. Otherwise the task is
	// posted to the GUI thread: a background thread must never execute GUI work
	// inline, and without a live event loop there is no GUI thread to post to,
	// so the task is dropped rather than run on the worker.
	if (IsRunningOnMainThread()) {
		task();
		return;
	}
#if defined(SPARK_DESKTOP_BUILD)
	crl::on_main(std::move(task));
#endif
}

QWidget *NullHostAdapter::mainWindow() {
	return nullptr;
}

void NullHostAdapter::showToast(const QString &) {
}

void NullHostAdapter::openMessage(PeerId, MsgId) {
}

std::optional<MessageSnapshot> NullHostAdapter::liveSnapshot(
		PeerId,
		MsgId) const {
	return std::nullopt;
}

bool NullHostAdapter::markItemDeleted(PeerId, MsgId, bool, TimeId) {
	return false;
}

void NullHostAdapter::requestItemRepaint(PeerId, MsgId) {
}

bool NullHostAdapter::injectDeletedItem(
		PeerId,
		TopicRootId,
		const DeletedRecord &) {
	return false;
}

void NullHostAdapter::showRevisionsBox(PeerId, MsgId) {
}

void NullHostAdapter::clearDeletedBadges() {
}

QVector<MessageSnapshot> NullHostAdapter::unreadSnapshots(
		PeerId,
		TopicRootId,
		int) const {
	return {};
}

MsgId NullHostAdapter::serverReadInboxMaxId(
		PeerId,
		TopicRootId) const {
	return 0;
}

int NullHostAdapter::countMessagesAbove(PeerId, TopicRootId, MsgId) const {
	return 0;
}

void NullHostAdapter::applyLocalGhostReadTill(
		PeerId,
		TopicRootId,
		MsgId) {
}

void NullHostAdapter::setUnreadCount(PeerId, TopicRootId, int) {
}

void NullHostAdapter::sendReadHistory(PeerId, TopicRootId, MsgId) {
}

void NullHostAdapter::sendAccountUpdateStatus(bool) {
}

void NullHostAdapter::setStoryViewed(PeerId, StoryId) {
}

void NullHostAdapter::pushTranslationToken(const QString &) {
}

void NullHostAdapter::finishTranslation() {
}

void NullHostAdapter::setTranslationBarVisible(bool) {
}

void NullHostAdapter::setComposerText(const QString &) {
}

QString NullHostAdapter::composerText() const {
	return {};
}

void NullHostAdapter::blurSensitiveChats(bool) {
}

void NullHostAdapter::setSparkMenusVisible(bool) {
}

void NullHostAdapter::setStreamerOverlaysVisible(bool) {
}

} // namespace Spark
