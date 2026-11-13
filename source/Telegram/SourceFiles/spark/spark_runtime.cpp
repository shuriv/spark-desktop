#include "spark/spark_runtime.h"

#include "spark/spark_async.h"
#include "spark/spark_host_adapter.h"
#include "spark/spark_settings.h"
#include "spark/storage/spark_database.h"
#include "spark/ai/spark_ai_engine.h"
#include "core/application.h"
#include "main/main_session.h"

#include <map>
#include <rpl/rpl.h>

namespace Spark {
namespace {

struct RuntimeState {
	std::map<AccountId, int> sessions;
	rpl::lifetime locks;
	AsyncQueue storage;
};

RuntimeState &state() {
	static RuntimeState result;
	return result;
}

}

void sessionStarted(Main::Session *session) {
	if (!session) {
		return;
	}
	attachAccountHost(session);
	auto &runtime = state();
	const auto first = runtime.sessions.empty();
	++runtime.sessions[static_cast<AccountId>(session->userId().bare)];
	if (!first) {
		return;
	}
	Core::App().passcodeLockChanges() | rpl::on_next([](bool locked) {
		auto &runtime = state();
		if (locked) {
			StorageQueue::instance().prepareSuspend();
			MemorySnapshotCache::instance().clear();
			runtime.storage.post([] { StorageQueue::instance().unmount(); });
		} else if (!SparkSettings::streamerMode()) {
			runtime.storage.post([] { StorageQueue::instance().remount(); });
		}
	}, runtime.locks);
	if (!Core::App().passcodeLocked() && !SparkSettings::streamerMode()) {
		StorageQueue::instance().prepareStart();
		runtime.storage.post([] { StorageQueue::instance().start(); });
	}
	Ai::Engine::instance().start();
}

void privacyModeChanged(bool active) {
	auto &runtime = state();
	if (active) {
		StorageQueue::instance().prepareSuspend();
		MemorySnapshotCache::instance().clear();
		runtime.storage.post([] { StorageQueue::instance().unmount(); });
	} else if (!Core::App().passcodeLocked()) {
		runtime.storage.post([] { StorageQueue::instance().remount(); });
	}
}

void sessionFinished(AccountId accountId) {
	detachAccountHost(accountId);
	auto &runtime = state();
	const auto found = runtime.sessions.find(accountId);
	if (found == runtime.sessions.end()) {
		return;
	}
	if (--found->second > 0) {
		return;
	}
	runtime.sessions.erase(found);
	if (!runtime.sessions.empty()) {
		return;
	}
	runtime.locks.destroy();
	runtime.storage.post([] { StorageQueue::instance().stop(); });
	runtime.storage.drain();
	MemorySnapshotCache::instance().clear();
	Ai::Engine::instance().stop();
}

}
