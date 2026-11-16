#include "spark/spark_runtime.h"

#include "spark/spark_async.h"
#include "spark/spark_host_adapter.h"
#include "spark/spark_settings.h"
#include "spark/storage/spark_database.h"
#include "spark/ai/spark_ai_engine.h"
#include "spark/plugins/spark_plugin_engine.h"
#include "spark/plugins/spark_python_modules.h"
#include "core/application.h"
#include "main/main_session.h"

#include <map>
#include <QtWidgets/QApplication>
#include <QtWidgets/QWidget>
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
	Plugins::PythonEngine::instance().accountAttached(static_cast<AccountId>(session->userId().bare));
	auto &runtime = state();
	const auto first = runtime.sessions.empty();
	++runtime.sessions[static_cast<AccountId>(session->userId().bare)];
	if (!first) {
		return;
	}
	Core::App().passcodeLockChanges() | rpl::on_next([](bool locked) {
		auto &runtime = state();
		if (locked) {
			Ai::Engine::instance().cancelAll();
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
	Plugins::PythonEngine::instance().requestStart();
}

void privacyModeChanged(bool active) {
	auto &runtime = state();
	if (active) {
		for (const auto widget : QApplication::topLevelWidgets()) {
			if (widget->property("sparkSensitiveOverlay").toBool()) { widget->close(); }
		}
	}
	for (const auto &[accountId, count] : runtime.sessions) {
		host(accountId).blurSensitiveChats(active);
		host(accountId).setSparkMenusVisible(!active);
		host(accountId).setStreamerOverlaysVisible(active);
	}
	if (active) {
		Ai::Engine::instance().cancelAll();
		StorageQueue::instance().prepareSuspend();
		MemorySnapshotCache::instance().clear();
		runtime.storage.post([] { StorageQueue::instance().unmount(); });
	} else if (!Core::App().passcodeLocked()) {
		runtime.storage.post([] { StorageQueue::instance().remount(); });
	}
}

void sessionFinished(AccountId accountId) {
	Ai::Engine::instance().cancelAccount(accountId);
	Plugins::PythonEngine::instance().accountDetached(accountId);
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
	Plugins::PythonEngine::instance().stop();
	runtime.storage.post([] { StorageQueue::instance().stop(); });
	runtime.storage.drain();
	MemorySnapshotCache::instance().clear();
	Ai::Engine::instance().stop();
}

}
