// Spark Desktop - strictly serial background executor.
//
// This is the single-writer executor used by Spark::StorageQueue. It plays the
// `crl::queue` role from the orchestrator spec: SQLite writes, embeddings and
// every other blocking operation are posted here and never run on the Qt main
// GUI thread (crl::on_main). Callbacks that must touch widgets are dispatched
// back through HostAdapter::runOnMain(), which the upstream build wires to
// crl::on_main.
//
// The executor is header-only and has no dependency on tdesktop internals, so
// the whole storage layer can be built and unit-tested standalone.
#pragma once

#include <condition_variable>
#include <cstddef>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>
#include <utility>

namespace Spark {

using Task = std::function<void()>;

class AsyncQueue final {
public:
	AsyncQueue() : _worker([this] { run(); }) {
	}

	AsyncQueue(const AsyncQueue &) = delete;
	AsyncQueue &operator=(const AsyncQueue &) = delete;
	AsyncQueue(AsyncQueue &&) = delete;
	AsyncQueue &operator=(AsyncQueue &&) = delete;

	~AsyncQueue() {
		stop();
	}

	// Enqueue work. Never blocks the caller; never executes inline.
	void post(Task task) {
		if (!task) {
			return;
		}
		{
			const std::lock_guard lock(_mutex);
			if (_stopping) {
				return;
			}
			_tasks.push_back(std::move(task));
			++_inFlight;
		}
		_wake.notify_one();
	}

	// Block until every task posted so far has completed. Used on shutdown and
	// before the Streamer hotkey unmounts the database.
	void drain() {
		std::unique_lock lock(_mutex);
		_idle.wait(lock, [this] { return _inFlight == 0; });
	}

	// Drain, then join. Idempotent.
	void stop() {
		{
			const std::lock_guard lock(_mutex);
			if (_stopping) {
				return;
			}
			_stopping = true;
		}
		_wake.notify_all();
		if (_worker.joinable() && _worker.get_id() != std::this_thread::get_id()) {
			_worker.join();
		}
	}

	[[nodiscard]] bool isStopping() const {
		const std::lock_guard lock(_mutex);
		return _stopping;
	}

	// Lets Database::withHandle() detect re-entrant calls from the writer
	// thread and avoid deadlocking on its own future.
	[[nodiscard]] std::thread::id threadId() const noexcept {
		return _worker.get_id();
	}

private:
	void run() {
		for (;;) {
			Task task;
			{
				std::unique_lock lock(_mutex);
				_wake.wait(lock, [this] {
					return _stopping || !_tasks.empty();
				});
				if (_tasks.empty()) {
					if (_stopping) {
						return;
					}
					continue;
				}
				task = std::move(_tasks.front());
				_tasks.pop_front();
			}
			task();
			{
				const std::lock_guard lock(_mutex);
				if (--_inFlight == 0) {
					_idle.notify_all();
				}
			}
		}
	}

	mutable std::mutex _mutex;
	std::condition_variable _wake;
	std::condition_variable _idle;
	std::deque<Task> _tasks;
	std::size_t _inFlight = 0;
	bool _stopping = false;
	std::thread _worker;
};

} // namespace Spark
