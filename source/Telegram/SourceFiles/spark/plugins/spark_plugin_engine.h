// Spark Desktop - Module C: embedded CPython 3.11 / pybind11 plugin runtime.
//
// Threading contract (strictly enforced by this class):
//   * start() constructs scoped_interpreter (the calling thread holds the GIL),
//     runs registerEmbeddedModules() + sys.path setup, then installs a
//     persistent gil_scoped_release so the Qt main GUI thread NEVER holds the
//     GIL for the rest of the interpreter's lifetime.
//   * ALL later Python work (classify / load / hook dispatch / app events) is
//     marshalled onto _pythonQueue, a strictly serial Spark::AsyncQueue. Every
//     dispatch acquires the GIL there with pybind11::gil_scoped_acquire.
//   * Blocking subprocess/SQLite work (installRequirements, settings bridge)
//     runs on worker threads and releases the GIL; UI mutations are posted
//     back through HostAdapter::runOnMain(). No GUI-thread SQLite, no
//     GIL-held network I/O.
#pragma once

#include <pybind11/embed.h>

#include <QtCore/QJsonObject>
#include <QtCore/QString>
#include <QtCore/QStringList>
#include <QtCore/QVector>

#include <atomic>
#include <cstddef>
#include <deque>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

// Spark includes
#include "spark/spark_async.h"
#include "spark/spark_types.h"
#include "spark/plugins/spark_python_modules.h"
#include <QtCore/QJsonArray>

namespace Spark {
namespace Plugins {

// Result of a hook chain.
//   * cancel  - a HookStrategy::CANCEL was raised anywhere in the chain.
//   * payload - the (possibly MODIFY-ed) object serialized as compact JSON so
//               it can cross the GIL/thread boundary without owning a live
//               Python reference. This is what the thread-safe entry points
//               onPreRequest/onUpdate/onSendMessage fill.
//   * modified- the live Python object, populated ONLY by the GIL-held
//               dispatchHook() helpers for callers that consume it under the
//               GIL. It is deliberately left empty by the thread-safe entry
//               points. Its destructor re-acquires the GIL before decref so a
//               HookOutcome may safely be destroyed on any thread.
struct HookOutcome {
	bool cancel = false;
	pybind11::object modified;
	QString payload;

	HookOutcome() = default;
	HookOutcome(const HookOutcome &) = delete;
	HookOutcome &operator=(const HookOutcome &) = delete;
	HookOutcome(HookOutcome &&) noexcept = default;
	HookOutcome &operator=(HookOutcome &&) noexcept = default;

	~HookOutcome() noexcept {
		if (modified && Py_IsInitialized()) {
			pybind11::gil_scoped_acquire gil;
			modified = pybind11::object();
		}
	}

	[[nodiscard]] bool hasModification() const noexcept {
		return !payload.isEmpty();
	}
};

class PythonEngine final {
public:
	[[nodiscard]] static PythonEngine &instance();

	[[nodiscard]] bool start();
	void stop();
	[[nodiscard]] bool running() const noexcept;

	// Static, GIL-free metadata/compatibility classification via Python ast.
	[[nodiscard]] PluginMeta classify(const QString &filePath) const;
	[[nodiscard]] QVector<PluginMeta> discoverPlugins() const;
	[[nodiscard]] bool loadPlugin(const PluginMeta &meta);
	void unloadPlugin(const QString &id);
	void unloadAll();
	[[nodiscard]] QVector<PluginMeta> loadedPlugins() const;
	[[nodiscard]] QVector<PluginMeta> loadedPlugins(AccountId accountId) const;
	[[nodiscard]] bool isPluginLoaded(AccountId accountId, const QString &pluginId) const;
	void dispatchAppEvent(int appEvent);
	void requestStart(std::function<void(bool)> done = {});
	void requestDiscover(std::function<void(QVector<PluginMeta>)> done);
	void requestLoad(PluginMeta meta, AccountId accountId, std::function<void(bool)> done);
	void requestUnload(QString id, AccountId accountId, std::function<void(bool)> done = {});
	void requestReload(PluginMeta meta, AccountId accountId, std::function<void(bool)> done = {});
	[[nodiscard]] bool uninstallPlugin(
		const QString &filePath,
		const QString &pluginId,
		QString *errorOut = nullptr);
	void notifyMessage(const MessageSnapshot &snapshot);
	void accountAttached(AccountId accountId);
	void accountDetached(AccountId accountId);
	[[nodiscard]] QVector<RegisteredMenuItem> cachedMenuItems(AccountId accountId) const;
	void requestMenu(RegisteredMenuItem item, QJsonObject context, std::function<void(bool)> done = {});
	void requestSettings(QString id, AccountId accountId, std::function<void(QJsonObject)> done);
	void requestSettingUpdate(QString id, AccountId accountId, QString key,
		QJsonValue value, std::function<void(bool)> done = {});

	// Runs `python -m pip install --target <site-packages> <reqs>` on an
	// AsyncQueue worker (never on the GUI thread, never holding the GIL),
	// capturing stdout/stderr and reporting failures through the console log.
	[[nodiscard]] bool installRequirements(const PluginMeta &meta);

	// ---- GIL-held dispatch helpers ---------------------------------------
	// dispatchHook() is the generic named-hook dispatcher; the five typed
	// helpers below are thin wrappers used by the MTProto patch seam. Every
	// one acquires the GIL and respects HookStrategy/HookResult. They return
	// the final (possibly modified) Python object.
	template <typename... Args>
	[[nodiscard]] pybind11::object dispatchHook(
		const char *hookName,
		const char *fieldName,
		pybind11::object payload,
		Args &&...extra);

	[[nodiscard]] pybind11::object preRequestHook(pybind11::object request);
	[[nodiscard]] pybind11::object postRequestHook(pybind11::object response);
	[[nodiscard]] pybind11::object onUpdateHook(pybind11::object update);
	[[nodiscard]] pybind11::object onUpdatesHook(pybind11::object updates);
	[[nodiscard]] pybind11::object sendMessageHook(pybind11::object params);

	// ---- Thread-safe concrete entry points --------------------------------
	// tlName + fields are C++-native (no live Python object crosses the GIL
	// boundary). Work is posted to _pythonQueue and the caller blocks only on
	// the returned std::future, so the GIL is never held on the GUI thread.
	[[nodiscard]] HookOutcome onPreRequest(
		const QString &tlName,
		const QJsonObject &fields);
	[[nodiscard]] HookOutcome onUpdate(
		const QString &tlName,
		const QJsonObject &fields);
	[[nodiscard]] HookOutcome onSendMessage(
		const QString &tlName,
		const QJsonObject &fields);
	[[nodiscard]] HookOutcome onSendMessage(
		AccountId accountId,
		PeerId peerId,
		const QString &text,
		MsgId replyToMsgId = 0,
		MsgId replyToTopMsgId = 0);

	// Bounded per-plugin ring buffer of console lines.
	[[nodiscard]] QString consoleLog(const QString &pluginId) const;
	void appendLog(const QString &pluginId, const QString &line) const;
	void clearConsoleLog(const QString &pluginId);

private:
	PythonEngine();
	~PythonEngine();
	PythonEngine(const PythonEngine &) = delete;
	PythonEngine &operator=(const PythonEngine &) = delete;

	// A hook-chain result: final value + whether CANCEL / MODIFY was raised.
	struct ChainResult {
		pybind11::object value;
		bool cancel = false;
		bool modified = false;
	};

	// Run fn on the serial python worker and block for its result. Executes
	// inline when already on the worker thread (avoids self-deadlock).
	template <typename F>
	[[nodiscard]] auto onPythonThread(F &&fn) const -> decltype(fn());

	void setupPythonEnvironment();
	void clearLoadedUnderGil();
	void refreshMenusUnderGil();
	void unloadPluginEntryUnderGil(const QString &key);
	[[nodiscard]] std::vector<pybind11::object> instancesUnderGil() const;
	[[nodiscard]] std::vector<pybind11::object> instancesUnderGilForAccount(
		AccountId accountId) const;
	[[nodiscard]] ChainResult runHookChain(
		const char *hookName,
		const char *fieldName,
		pybind11::object payload,
		pybind11::tuple extras) const;
	[[nodiscard]] ChainResult runHookChainForAccount(
		AccountId accountId,
		const char *hookName,
		const char *fieldName,
		pybind11::object payload,
		pybind11::tuple extras) const;
	[[nodiscard]] HookOutcome dispatchFromNative(
		const char *hookName,
		const char *fieldName,
		const QString &tlName,
		const QJsonObject &fields) const;
	[[nodiscard]] static QString loadedKey(
		AccountId accountId,
		const QString &pluginId);
	[[nodiscard]] static int appEventFromQt(int qtEvent) noexcept;

	struct Loaded {
		PluginMeta meta;
		AccountId accountId = 0;
		std::string moduleName;
		std::string packageName;
		pybind11::object module;
		pybind11::object instance;
		QJsonArray settings;
	};

	std::unique_ptr<pybind11::scoped_interpreter> _interpreter;
	std::unique_ptr<pybind11::gil_scoped_release> _gilRelease;
	mutable std::unique_ptr<AsyncQueue> _pythonQueue;
	std::unique_ptr<AsyncQueue> _ioQueue;

	mutable std::mutex _stateMutex;
	std::unordered_map<QString, Loaded> _loaded;
	std::vector<AccountId> _liveAccounts;
	QVector<RegisteredMenuItem> _menuCache;
	std::uint64_t _menuGeneration = 0;
	mutable std::unordered_map<QString, std::deque<QString>> _logs; // guarded by _stateMutex
	std::atomic<bool> _running{ false };
};

// ---------------------------------------------------------------------------
// Template definitions (must live in the header).
// ---------------------------------------------------------------------------

template <typename F>
auto PythonEngine::onPythonThread(F &&fn) const -> decltype(fn()) {
	using T = decltype(fn());
	if (_pythonQueue
		&& std::this_thread::get_id() == _pythonQueue->threadId()) {
		return fn(); // already on the strictly serial python worker
	}
	auto promise = std::make_shared<std::promise<T>>();
	auto future = promise->get_future();
	AsyncQueue *queue = _pythonQueue.get();
	if (!queue) {
		if constexpr (std::is_void_v<T>) {
			return;
		} else {
			return T{};
		}
	}
	queue->post([promise, f = std::forward<F>(fn)]() mutable {
		try {
			if constexpr (std::is_void_v<T>) {
				f();
				promise->set_value();
			} else {
				promise->set_value(f());
			}
		} catch (...) {
			promise->set_exception(std::current_exception());
		}
	});
	return future.get();
}

template <typename... Args>
pybind11::object PythonEngine::dispatchHook(
		const char *hookName,
		const char *fieldName,
		pybind11::object payload,
		Args &&...extra) {
	pybind11::gil_scoped_acquire gil;
	pybind11::tuple extras = pybind11::make_tuple(
		std::forward<Args>(extra)...);
	ChainResult chain = runHookChain(
		hookName, fieldName, std::move(payload), extras);
	return chain.value;
}

} // namespace Plugins
} // namespace Spark
