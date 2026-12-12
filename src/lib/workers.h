
#pragma once

#include <thread>
#include <atomic>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <future>
#include <memory>
#include <stdexcept>
#include <utility>
#include <optional>
#include <queue>
#include <tuple>
#include <type_traits>
#include <exception>
#include <cstddef>


//| MARK: Worker
class Worker {
private:
	enum class State {
		Stopped,
		Running,
		Paused
	};

	std::thread workerThread;
	std::mutex mtx;
	std::condition_variable cv;

	State state = State::Stopped;
	bool shutdown = false;

	void worker_loop(std::function<void()> function) {
		{
			std::unique_lock<std::mutex> lock(mtx);

			cv.wait(lock, [&] {
				return state != State::Paused || shutdown;
			});

			if (shutdown)
				return;
		}

		function();

		{
			std::lock_guard<std::mutex> lock(mtx);
			state = State::Stopped;
		}

		cv.notify_all();
	}

public:
	Worker() = default;

	~Worker() {
		stop();
	}

	Worker(const Worker&) = delete;
	Worker& operator=(const Worker&) = delete;

	// Starts the worker with a function.
	template<typename F>
	auto start(F&& function) -> std::future<std::invoke_result_t<F>> {
		using R = std::invoke_result_t<F>;

		std::lock_guard<std::mutex> lock(mtx);

		if (state != State::Stopped || workerThread.joinable())
			throw std::runtime_error("Worker is already active.");

		shutdown = false;
		state = State::Running;

		auto task = std::make_shared<std::packaged_task<R()>>(
			std::forward<F>(function)
		);

		auto result = task->get_future();

		workerThread = std::thread([this, task] {
			worker_loop([task] {
				(*task)();
			});
		});

		return result;
	}

	// Temporarily pauses execution.
	void pause() {
		std::lock_guard<std::mutex> lock(mtx);

		if (state == State::Running)
			state = State::Paused;
	}

	// Resumes execution.
	void resume() {
		{
			std::lock_guard<std::mutex> lock(mtx);

			if (state == State::Paused)
				state = State::Running;
		}

		cv.notify_one();
	}

	// Stops execution and joins the thread.
	void stop() {
		{
			std::lock_guard<std::mutex> lock(mtx);

			shutdown = true;
			state = State::Stopped;
		}

		cv.notify_all();

		if (workerThread.joinable())
			workerThread.join();
	}

	bool is_running() {
		std::lock_guard<std::mutex> lock(mtx);
		return state == State::Running;
	}

	bool is_paused() {
		std::lock_guard<std::mutex> lock(mtx);
		return state == State::Paused;
	}

	bool is_stopped() {
		std::lock_guard<std::mutex> lock(mtx);
		return state == State::Stopped;
	}
};


//| MARK: GenWorker
template<typename T>
class GeneratorWorker {
private:
	std::thread workerThread;
	std::mutex mtx;
	std::condition_variable cv;

	bool shutdown = false;
	bool paused = false;
	bool started = false;

	bool requestPending = false;
	bool valueReady = false;
	bool finished = false;

	std::optional<T> value;
	std::exception_ptr error;

	template<typename F>
	void worker_loop(F function) {
		while (true) {
			{
				std::unique_lock<std::mutex> lock(mtx);

				cv.wait(lock, [&] {
					return shutdown || (!paused && requestPending);
				});

				if (shutdown)
					break;

				requestPending = false;
			}

			// Execute the function outside the lock.
			try {
				T result = std::invoke(function);

				std::unique_lock<std::mutex> lock(mtx);

				if (shutdown)
					break;

				value.emplace(std::move(result));
				valueReady = true;

				cv.notify_all();

				// Wait until the consumer retrieves the value.
				cv.wait(lock, [&] {
					return shutdown || !valueReady;
				});

				if (shutdown)
					break;
			}
			catch (...) {
				std::lock_guard<std::mutex> lock(mtx);
				error = std::current_exception();
				finished = true;
				cv.notify_all();
				return;
			}
		}

		{
			std::lock_guard<std::mutex> lock(mtx);
			finished = true;
		}

		cv.notify_all();
	}

public:
	GeneratorWorker() = default;

	~GeneratorWorker() {
		stop();
	}

	GeneratorWorker(const GeneratorWorker&) = delete;
	GeneratorWorker& operator=(const GeneratorWorker&) = delete;

	// Starts the generator.
	template<typename F>
	void start(F&& function) {
		std::lock_guard<std::mutex> lock(mtx);

		if (started || workerThread.joinable())
			throw std::runtime_error("Generator is already started.");

		shutdown = false;
		paused = false;
		requestPending = false;
		valueReady = false;
		finished = false;
		value.reset();
		error = nullptr;
		started = true;

		workerThread = std::thread(
			[this, function = std::forward<F>(function)]() mutable {
				worker_loop(std::move(function));
			}
		);
	}

	// Retrieves the next generated value.
	// Blocks until a value is available or the generator stops.
	std::optional<T> next() {
		std::unique_lock<std::mutex> lock(mtx);

		if (!started)
			throw std::runtime_error("Generator has not been started.");

		if (finished && !valueReady) {
			if (error)
				std::rethrow_exception(std::exchange(error, nullptr));

			return std::nullopt;
		}

		requestPending = true;
		cv.notify_one();

		cv.wait(lock, [&] {
			return valueReady || finished;
		});

		if (error)
			std::rethrow_exception(std::exchange(error, nullptr));

		if (finished && !valueReady)
			return std::nullopt;

		std::optional<T> result(std::move(value));
		value.reset();
		valueReady = false;

		lock.unlock();
		cv.notify_one();

		return result;
	}

	void pause() {
		std::lock_guard<std::mutex> lock(mtx);
		paused = true;
	}

	void resume() {
		{
			std::lock_guard<std::mutex> lock(mtx);
			paused = false;
		}

		cv.notify_all();
	}

	void stop() {
		{
			std::lock_guard<std::mutex> lock(mtx);

			shutdown = true;
			paused = false;
			requestPending = false;
			valueReady = false;
			value.reset();
		}

		cv.notify_all();

		if (workerThread.joinable())
			workerThread.join();

		{
			std::lock_guard<std::mutex> lock(mtx);
			started = false;
		}
	}

	bool is_running() {
		std::lock_guard<std::mutex> lock(mtx);
		return started && !shutdown && !paused && !finished;
	}

	bool is_paused() {
		std::lock_guard<std::mutex> lock(mtx);
		return paused;
	}

	bool is_stopped() {
		std::lock_guard<std::mutex> lock(mtx);
		return !started || shutdown || finished;
	}
};


//| MARK: Taskworker
template<typename Signature>
class TaskWorker;

template<typename R, typename... Args>
class TaskWorker<R(Args...)> {
private:
	std::thread workerThread;
	std::mutex mtx;
	std::condition_variable cv;

	std::queue<std::function<void()>> jobs;
	std::function<R(Args...)> function;

	bool started = false;
	bool stopping = false;
	bool executing = false;

	void worker_loop() {
		while (true) {
			std::function<void()> job;

			{
				std::unique_lock<std::mutex> lock(mtx);

				cv.wait(lock, [&] {
					return stopping || !jobs.empty();
				});

				if (stopping && jobs.empty())
					return;

				job = std::move(jobs.front());
				jobs.pop();

				executing = true;
			}

			job();

			{
				std::lock_guard<std::mutex> lock(mtx);
				executing = false;
			}

			cv.notify_all();
		}
	}

public:
	TaskWorker() = default;

	~TaskWorker() {
		stop();
	}

	TaskWorker(const TaskWorker&) = delete;
	TaskWorker& operator=(const TaskWorker&) = delete;

	// Binds an object and its member function.
	template<typename T, typename Method>
	void start(T&& object, Method method) {
		std::lock_guard<std::mutex> lock(mtx);

		if (started || workerThread.joinable())
			throw std::runtime_error("Worker is already started.");

		static_assert(
			std::is_invocable_r_v<R, Method, T&, Args...>,
			"Member function does not match worker signature."
		);

		function = [&object, method](Args... args) -> R {
			return std::invoke(
				method,
				object,
				std::forward<Args>(args)...
			);
		};

		stopping = false;
		started = true;

		try {
			workerThread = std::thread(
				&TaskWorker::worker_loop, this
			);
		}
		catch (...) {
			started = false;
			function = {};
			throw;
		}
	}

	// Queues a function call and returns its future.
	std::future<R> run(Args... args) {
		std::shared_ptr<std::packaged_task<R()>> task;
		std::future<R> result;

		{
			std::lock_guard<std::mutex> lock(mtx);

			if (!started || stopping)
				throw std::runtime_error("Worker is not available.");

			task = std::make_shared<std::packaged_task<R()>>(
				[function = function,
				 args = std::make_tuple(std::forward<Args>(args)...)]() mutable -> R {
					return std::apply(function, std::move(args));
				}
			);

			result = task->get_future();

			jobs.emplace([task] {
				(*task)();
			});
		}

		cv.notify_one();

		return result;
	}

	// Stops the worker after processing queued jobs.
	void stop() {
		{
			std::lock_guard<std::mutex> lock(mtx);

			if (!started)
				return;

			if (workerThread.get_id() == std::this_thread::get_id())
				throw std::runtime_error("Worker cannot join itself.");

			stopping = true;
		}

		cv.notify_all();

		if (workerThread.joinable())
			workerThread.join();

		{
			std::lock_guard<std::mutex> lock(mtx);

			started = false;
			stopping = false;
			executing = false;
			function = {};
		}
	}

	bool is_running() {
		std::lock_guard<std::mutex> lock(mtx);
		return executing;
	}

	bool is_stopped() {
		std::lock_guard<std::mutex> lock(mtx);
		return !started;
	}

	size_t num_jobs() {
		std::lock_guard<std::mutex> lock(mtx);
		return jobs.size();
	}
};
