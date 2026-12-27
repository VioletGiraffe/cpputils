#include "compiler/compiler_warnings_control.h"

DISABLE_COMPILER_WARNINGS
#include "3rdparty/catch2/catch.hpp"
RESTORE_COMPILER_WARNINGS

#include "utility/macro_utils.h"
#include "threading/cthreadpool.h"
#include "threading/thread_helpers.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <future>
#include <iostream>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#ifdef _WIN32
#include <Windows.h>
#endif

TEST_CASE("CpuCount test", "[threadpool]")
{
	const auto count = CpuCount::get();

	std::cout << "Logical processors: " << count.logicalProcessorCount() << '\n';
	std::cout << "Physical cores: " << count.physicalCoreCount() << '\n';
	std::cout << "Performance cores: " << count.performanceCoreCount() << '\n';
	std::cout << "Efficiency cores: " << count.efficiencyCoreCount() << '\n';
	std::cout << std::flush;

	REQUIRE(count.physicalCoreCount() > 0);
	REQUIRE(count.logicalProcessorCount() > 0);
	REQUIRE(count.performanceCoreCount() > 0);
	REQUIRE(count.efficiencyCoreCount() + count.performanceCoreCount() == count.physicalCoreCount());
	REQUIRE(count.logicalProcessorCount() >= count.physicalCoreCount());
}

#ifdef _WIN32
TEST_CASE("setThreadName sets a name up to the length of its buffer", "[thread_helpers]")
{
	const auto nameAfterSetting = [](const size_t length) {
		std::wstring result;
		std::thread([&] {
			setThreadName("before");
			setThreadName(std::string(length, 'a'));
			if (PWSTR name = nullptr; SUCCEEDED(::GetThreadDescription(::GetCurrentThread(), &name)))
			{
				result = name;
				::LocalFree(name);
			}
		}).join();
		return result;
	};

	CHECK(nameAfterSetting(0).empty());
	CHECK(nameAfterSetting(10) == std::wstring(10, L'a'));
	CHECK(nameAfterSetting(255) == std::wstring(255, L'a')); // With its null, fills the buffer
	CHECK(nameAfterSetting(256) == L"before");
}
#endif

TEST_CASE("thread pool construction and destruction", "[threadpool]")
{
try {
	SECTION("Single thread") {
		CThreadPool pool(1, "Test thread pool " STRINGIFY_ARGUMENT(__LINE__));
	}

	SECTION("Many threads") {
		CThreadPool pool(std::thread::hardware_concurrency() * 3, "Test thread pool " STRINGIFY_ARGUMENT(__LINE__));
	}
}
catch(...) {
	FAIL();
	return;
}

	SUCCEED();
}

TEST_CASE("Basic functionality", "[threadpool]")
{
	SECTION("Single thread") {
		{
			int a = 0;
			CThreadPool pool(1, "Test thread pool " STRINGIFY_ARGUMENT(__LINE__));
			pool.enqueue([&a] {++a;});
			while (pool.queueLength() > 0);
			pool.finishAllThreads();
			REQUIRE(a == 1);
		}

		{
			std::atomic_int a = 0;
			CThreadPool pool(1, "Test thread pool " STRINGIFY_ARGUMENT(__LINE__));
			for (int i = 0; i < 100; ++i)
				pool.enqueue([&a] {++a;});

			while (pool.queueLength() > 0);
			pool.finishAllThreads();
			REQUIRE(a == 100);
		}
	}

	SECTION("Many threads") {
		{
			int a = 0;
			CThreadPool pool(std::thread::hardware_concurrency() * 3, "Test thread pool " STRINGIFY_ARGUMENT(__LINE__));
			pool.enqueue([&a] {++a; });
			while (pool.queueLength() > 0);
			pool.finishAllThreads();
			REQUIRE(a == 1);
		}

		{
			std::atomic_int a = 0;
			CThreadPool pool(std::thread::hardware_concurrency() * 3, "Test thread pool " STRINGIFY_ARGUMENT(__LINE__));
			static constexpr size_t N = 500;
			for (size_t i = 0; i < N; ++i)
				pool.enqueue([&a] {++a; });

			while (pool.queueLength() > 0);
			pool.finishAllThreads();
			REQUIRE(a == N);
		}
	}

	SUCCEED();
}

// A single completion counter would itself become the dominant contention point of a nanotask bench;
// 31 slots dilute the increments while still allowing an exact total.
struct BenchWorkload
{
	static constexpr size_t slotCount = 31;
	std::array<std::atomic_uint32_t, slotCount> slots;

	void reset() noexcept { std::fill(slots.begin(), slots.end(), 0); }
	[[nodiscard]] uint32_t total() const noexcept { return std::accumulate(slots.begin(), slots.end(), 0u); }
};

// Not just the queueLength() spin: queueLength() == 0 does not cover popped-but-still-executing tasks,
// and a straggler's increment landing after the next sample's reset() would corrupt that sample's count.
static void waitForCompletion(CThreadPool& pool, const BenchWorkload& workload, const size_t expectedTotal)
{
	// Yield: queueLength() is a single atomic load, and a full-speed spin on it would keep stealing the
	// cache line every worker must update per pop (and hog a core the oversubscribed benches need)
	while (pool.queueLength() > 0)
		std::this_thread::yield();
	// Popped-but-still-executing stragglers can run for milliseconds (spin-task benches), so wait them out
	// with fine-grained yields first - the 10ms sleep quantization would drown an ~8ms sample. The sleep
	// loop stays as a ~1s cap for a genuinely lost task.
	const auto yieldDeadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(50);
	while (workload.total() != expectedTotal && std::chrono::steady_clock::now() < yieldDeadline)
		std::this_thread::yield();
	for (int i = 0; i < 100 && workload.total() != expectedTotal; ++i)
		std::this_thread::sleep_for(std::chrono::milliseconds(10));
}

// Busy-work of a controlled duration. A volatile loop rather than sleep: a sleeping worker releases its core,
// understating contention, whereas real tasks compute throughout.
static void spinFor(const uint32_t iterations) noexcept
{
	// Not ++i: incrementing a volatile is deprecated since C++20.
	// A statement, not the loop's increment clause: GCC's -Wvolatile flags the assignment's value as used there.
	for (volatile uint32_t i = 0; i < iterations;)
		i = i + 1;
}

// Calibrated once per run. Fastest of several probes, since preemption and a pre-turbo clock can only understate
// the rate: an undercount silently shortens every calibrated task, taking a regime bench off its regime.
static uint32_t spinIterationsPerMicrosecond()
{
	static const uint32_t iterationsPerUs = [] {
		constexpr uint32_t probeIterations = 1'000'000;
		spinFor(probeIterations); // Discarded: ramps the core out of its idle clock state

		uint32_t fastest = 1;
		for (int probe = 0; probe < 5; ++probe)
		{
			const auto start = std::chrono::steady_clock::now();
			spinFor(probeIterations);
			const auto elapsedUs = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - start).count();
			fastest = std::max(fastest, static_cast<uint32_t>(probeIterations / std::max<int64_t>(elapsedUs, 1)));
		}

		::printf("Spin calibration: %u iterations/us\n", fastest);
		return fastest;
	}();
	return iterationsPerUs;
}

static void bench(const uint32_t nThreads)
{
	BenchWorkload workload;

	CThreadPool pool(nThreads, "Test thread pool " STRINGIFY_ARGUMENT(__LINE__));
	pool.waitUntilStarted();

	static constexpr size_t N = 100'000;

	BENCHMARK("Nanotasks") {
		workload.reset();
		for (size_t i = 0; i < N; ++i)
			pool.enqueue([&workload, i{ i * 4999 }] { ++workload.slots[i % BenchWorkload::slotCount]; });

		waitForCompletion(pool, workload, N);

		REQUIRE(workload.total() == N);
		return pool.queueLength();
	};
}

static int64_t elapsedMs(std::chrono::steady_clock::time_point start)
{
	return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
}

// The two [stealing] tests pin the work-stealing behavior: a task gets run by a worker other than its lane's
// owner. enqueue() assigns lanes round-robin with stride 1, so both tests place their tasks exactly, not
// statistically.

TEST_CASE("N sleep tasks on N threads run concurrently", "[threadpool][stealing]")
{
	// One task per lane, but the wakeups are unrouted: notify_one picks an arbitrary parked worker, which owns
	// the task's lane only 1 time in 8. So ~7 of the 8 tasks run on a worker that had to steal them - the
	// property that makes one unrouted notify per task sufficient. Sleep-based, so core count does not matter.
	CThreadPool pool(8, "Test thread pool " STRINGIFY_ARGUMENT(__LINE__));
	pool.waitUntilStarted();

	// Diagnostics for failures: when and on which worker each task ran. One writer per slot, synchronized by
	// the futures, so no atomics needed.
	struct TaskTrace { int64_t startMs = -1; std::thread::id threadId; };

	for (int round = 0; round < 3; ++round)
	{
		std::array<TaskTrace, 8> traces{};
		std::vector<std::future<void>> futures;
		const auto start = std::chrono::steady_clock::now();
		for (int i = 0; i < 8; ++i)
		{
			futures.push_back(pool.enqueueWithFuture([&traces, i, start] {
				traces[i] = { elapsedMs(start), std::this_thread::get_id() };
				std::this_thread::sleep_for(std::chrono::milliseconds(100));
			}));
		}
		for (auto& f : futures)
			f.get();

		int64_t latestStartMs = 0;
		std::ostringstream diag;
		for (int i = 0; i < 8; ++i)
		{
			latestStartMs = std::max(latestStartMs, traces[i].startMs);
			diag << "task " << i << ": started +" << traces[i].startMs << " ms on thread " << traces[i].threadId << '\n';
		}
		INFO(diag.str());
		INFO("Round " << round << " took " << elapsedMs(start) << " ms");
		// Assert on start times, not wall time: a missed steal shows as a straggler starting at +100 ms or later
		// (once the first worker frees up), while wall time also includes sleep_for overshoot, which is pure noise
		// on a loaded CI runner (observed on a shared macOS runner: the 100 ms of sleeping took 175 ms).
		CHECK(latestStartMs < 75);
	}
}

TEST_CASE("Tasks queued behind a busy worker are picked up promptly", "[threadpool][stealing]")
{
	// A long task occupies its lane's owner; round-robin puts exactly 8 of the 32 trivial tasks back on that
	// lane, and idle workers must take those over instead of letting them wait out the blocker.
	std::atomic_bool blockerStarted{ false };
	CThreadPool pool(4, "Test thread pool " STRINGIFY_ARGUMENT(__LINE__));
	pool.waitUntilStarted();

	pool.enqueue([&blockerStarted] {
		blockerStarted = true;
		std::this_thread::sleep_for(std::chrono::milliseconds(500));
	});
	while (!blockerStarted)
		std::this_thread::yield();

	std::vector<std::future<void>> futures;
	const auto start = std::chrono::steady_clock::now();
	for (int i = 0; i < 32; ++i)
		futures.push_back(pool.enqueueWithFuture([] {}));
	for (auto& f : futures)
		f.get();

	CHECK(elapsedMs(start) < 250);
}

TEST_CASE("Park/wake churn does not lose wakeups", "[threadpool]")
{
	// Each round drains the pool to idle and then a single task must arrive through the idle-wake gate.
	// 1000 rounds sample both worker states: parked in the condvar wait, and mid-transition around it.
	// One lost wake stalls its round for the full 5000 ms idle timeout - unmissable against this budget.
	CThreadPool pool(4, "Test thread pool " STRINGIFY_ARGUMENT(__LINE__));
	pool.waitUntilStarted();

	const auto start = std::chrono::steady_clock::now();
	for (int i = 0; i < 1000; ++i)
		pool.enqueueWithFuture([] {}).get();

	// Generous for loaded CI runners (1000 sequential wake round-trips), yet a single lost wake costs +5000 ms
	CHECK(elapsedMs(start) < 4000);
}

TEST_CASE("Concurrent enqueue from multiple producer threads", "[threadpool]")
{
	// enqueue() must be callable from any thread: the lane mutexes, _queuedCount and the idle-wake gate are
	// the shared state under test. The final count proves no task was lost or duplicated.
	std::atomic_int counter{ 0 };
	CThreadPool pool(4, "Test thread pool " STRINGIFY_ARGUMENT(__LINE__));
	pool.waitUntilStarted();

	static constexpr int nProducers = 8;
	static constexpr int tasksPerProducer = 10'000;

	std::vector<std::thread> producers;
	for (int p = 0; p < nProducers; ++p)
	{
		producers.emplace_back([&pool, &counter] {
			for (int i = 0; i < tasksPerProducer; ++i)
				pool.enqueue([&counter] { ++counter; });
		});
	}
	for (auto& t : producers)
		t.join();

	pool.finishAllThreads(true);
	REQUIRE(counter == nProducers * tasksPerProducer);
}

// Executes one node of a binary task tree: counts itself, spawns two children down to depth 0
static void runFanOutTask(CThreadPool& pool, std::atomic_int& counter, int depth)
{
	++counter;
	if (depth > 0)
	{
		pool.enqueue([&pool, &counter, depth] { runFanOutTask(pool, counter, depth - 1); });
		pool.enqueue([&pool, &counter, depth] { runFanOutTask(pool, counter, depth - 1); });
	}
}

TEST_CASE("Tasks enqueueing further tasks", "[threadpool]")
{
	// A worker is also a valid producer: mid-task enqueues must wake idle peers and must not deadlock
	// (enqueue takes no pool-wide lock, so enqueueing while the calling worker holds the shared pop+execute
	// lock is safe - this pins that property).
	std::atomic_int counter{ 0 };
	CThreadPool pool(4, "Test thread pool " STRINGIFY_ARGUMENT(__LINE__));
	pool.waitUntilStarted();

	static constexpr int depth = 12;
	static constexpr int expected = (1 << (depth + 1)) - 1; // node count of the full binary tree
	pool.enqueue([&pool, &counter] { runFanOutTask(pool, counter, depth); });

	const auto start = std::chrono::steady_clock::now();
	while (counter < expected && elapsedMs(start) < 5000)
		std::this_thread::yield();
	REQUIRE(counter == expected);
}

TEST_CASE("parallelFor executes every index exactly once", "[threadpool][parallelfor]")
{
	CThreadPool pool(4, "Test thread pool " STRINGIFY_ARGUMENT(__LINE__));
	pool.waitUntilStarted();

	for (const size_t count : { size_t{ 0 }, size_t{ 1 }, size_t{ 3 }, size_t{ 4 }, size_t{ 100 }, size_t{ 10'000 } })
	{
		std::vector<std::atomic_int> hits(count);
		pool.parallelFor(count, [&hits](size_t i) { ++hits[i]; });
		size_t wrongCount = 0;
		for (const auto& h : hits)
			wrongCount += h != 1 ? 1 : 0;
		INFO("count = " << count);
		REQUIRE(wrongCount == 0);
	}
}

TEST_CASE("parallelFor runs indices concurrently", "[threadpool][parallelfor]")
{
	// 8 sleeps over 7 workers + the calling thread: concurrent execution takes ~100 ms; any serialization
	// shows up as a multiple of that. Sleep-based, so core count does not matter.
	CThreadPool pool(7, "Test thread pool " STRINGIFY_ARGUMENT(__LINE__));
	pool.waitUntilStarted();

	const auto start = std::chrono::steady_clock::now();
	pool.parallelFor(8, [](size_t) { std::this_thread::sleep_for(std::chrono::milliseconds(100)); });
	CHECK(elapsedMs(start) < 400); // fully sequential would be 800 ms; generous margin for loaded CI runners
}

TEST_CASE("parallelFor with every worker busy completes via the calling thread", "[threadpool][parallelfor]")
{
	// Both workers are held by 500 ms blockers, so nothing but the calling thread can run the indices: it must
	// drain the whole range alone, well before any worker frees up. This pins the caller-participation property
	// that makes parallelFor deadlock-free on a saturated pool.
	std::atomic_int blockersStarted{ 0 };
	CThreadPool pool(2, "Test thread pool " STRINGIFY_ARGUMENT(__LINE__));
	pool.waitUntilStarted();

	for (int i = 0; i < 2; ++i)
	{
		pool.enqueue([&blockersStarted] {
			++blockersStarted;
			std::this_thread::sleep_for(std::chrono::milliseconds(500));
		});
	}
	while (blockersStarted < 2)
		std::this_thread::yield();

	const auto start = std::chrono::steady_clock::now();
	std::atomic_int counter{ 0 };
	pool.parallelFor(64, [&counter](size_t) { ++counter; });
	REQUIRE(counter == 64);
	CHECK(elapsedMs(start) < 250);
}

TEST_CASE("Nested parallelFor from inside pool tasks does not deadlock", "[threadpool][parallelfor]")
{
	// More outer tasks than workers, and every outer task blocks inside a parallelFor of its own - no worker is
	// ever free to help another's batch, so each nested call must complete through its calling (worker) thread.
	std::atomic_int total{ 0 };
	CThreadPool pool(4, "Test thread pool " STRINGIFY_ARGUMENT(__LINE__));
	pool.waitUntilStarted();

	std::vector<std::future<void>> futures;
	for (int i = 0; i < 8; ++i)
	{
		futures.push_back(pool.enqueueWithFuture([&pool, &total] {
			pool.parallelFor(1000, [&total](size_t) { ++total; });
		}));
	}
	for (auto& f : futures)
		f.get();
	REQUIRE(total == 8000);
}

TEST_CASE("parallelFor contains a throwing fn and still completes", "[threadpool][parallelfor]")
{
	// A throwing fn must not strand the batch: the throw is contained + logged, the completion count still advances,
	// and parallelFor returns instead of hanging. Every index's fn is entered exactly once - hits[i] is bumped
	// before the throw - so a full count proves nothing was skipped.
	CThreadPool pool(4, "Test thread pool " STRINGIFY_ARGUMENT(__LINE__));
	pool.waitUntilStarted();

	static constexpr size_t count = 64;
	std::vector<std::atomic_int> hits(count);
	pool.parallelFor(count, [&hits](size_t i) {
		++hits[i];
		if (i % 7 == 0)
			throw std::runtime_error("deliberate parallelFor failure");
	});

	size_t ranCount = 0;
	for (const auto& h : hits)
		ranCount += h == 1 ? 1 : 0;
	REQUIRE(ranCount == count);
}

TEST_CASE("parallelForAsync executes every index exactly once before completing", "[threadpool][parallelforasync]")
{
	CThreadPool pool(4, "Test thread pool " STRINGIFY_ARGUMENT(__LINE__));
	pool.waitUntilStarted();

	for (const size_t count : { size_t{ 0 }, size_t{ 1 }, size_t{ 3 }, size_t{ 4 }, size_t{ 100 }, size_t{ 10'000 } })
	{
		std::vector<std::atomic_int> hits(count);
		std::promise<void> donePromise;
		pool.parallelForAsync(count, [&hits](size_t i) { ++hits[i]; }, [&donePromise] { donePromise.set_value(); });
		donePromise.get_future().get(); // count == 0 must complete too - hangs here if it does not

		size_t wrongCount = 0;
		for (const auto& h : hits)
			wrongCount += h != 1 ? 1 : 0;
		INFO("count = " << count);
		REQUIRE(wrongCount == 0);
	}
}

TEST_CASE("parallelForAsync does not block the caller; onAllCompleted runs last on a worker", "[threadpool][parallelforasync]")
{
	CThreadPool pool(4, "Test thread pool " STRINGIFY_ARGUMENT(__LINE__));
	pool.waitUntilStarted();

	std::atomic_bool callerReturned{ false };
	std::atomic_int executed{ 0 };
	int executedAtCompletion = -1;
	std::thread::id completionThreadId;
	std::promise<void> donePromise;

	pool.parallelForAsync(64,
		[&callerReturned, &executed](size_t) {
			// Gates every index on the caller having already returned: a blocking dispatch could never finish
			while (!callerReturned)
				std::this_thread::yield();
			++executed;
		},
		[&executed, &executedAtCompletion, &completionThreadId, &donePromise] {
			executedAtCompletion = executed;
			completionThreadId = std::this_thread::get_id();
			donePromise.set_value();
		});
	callerReturned = true;

	donePromise.get_future().get();
	REQUIRE(executedAtCompletion == 64);
	CHECK(completionThreadId != std::this_thread::get_id());
}

// The tests below pin behavior that work stealing must not break.

TEST_CASE("Shutdown of an idle pool is prompt", "[threadpool]")
{
	// Parked workers sit in a 5000 ms wait; pool shutdown must wake them via the notify, not the timeout.
	CThreadPool pool(4, "Test thread pool " STRINGIFY_ARGUMENT(__LINE__));
	pool.waitUntilStarted();
	std::this_thread::sleep_for(std::chrono::milliseconds(50)); // let the workers reach the parked wait

	const auto start = std::chrono::steady_clock::now();
	pool.finishAllThreads();
	CHECK(elapsedMs(start) < 1000);
}

TEST_CASE("Destruction with a busy worker and a queued backlog", "[threadpool]")
{
	// The pool-wide stop request lands while the worker is mid-task; once the blocker finishes, the worker must
	// exit its loop abandoning the backlog (the default is completePendingTasks == false) - promptly, not via
	// the idle timeout.
	std::atomic_bool blockerStarted{ false };
	std::atomic_int backlogRun{ 0 };
	std::chrono::steady_clock::time_point destructionStart;
	{
		CThreadPool pool(1, "Test thread pool " STRINGIFY_ARGUMENT(__LINE__));
		pool.enqueue([&blockerStarted] {
			blockerStarted = true;
			std::this_thread::sleep_for(std::chrono::milliseconds(300));
		});
		while (!blockerStarted)
			std::this_thread::yield();

		for (int i = 0; i < 50; ++i)
			pool.enqueue([&backlogRun] { ++backlogRun; });
		destructionStart = std::chrono::steady_clock::now();
	}
	CHECK(elapsedMs(destructionStart) < 2000); // ~300 ms of blocker remainder, never the 5000 ms idle timeout
	REQUIRE(backlogRun == 0);
}

TEST_CASE("Abandoning shutdown does not wait for a running task", "[threadpool]")
{
	bool abandonExplicitly = false;
	SECTION("by the destructor's policy") {}
	SECTION("by abandonAllThreads() before a waiting destructor") { abandonExplicitly = true; }

	// The blocked task co-owns everything it touches, as abandonAllThreads() requires.
	auto started = std::make_shared<std::atomic_bool>(false);
	auto finished = std::make_shared<std::promise<void>>();
	auto backlogRun = std::make_shared<std::atomic_int>(0);
	std::future<void> finishedFuture = finished->get_future();
	std::promise<void> release;

	const auto start = std::chrono::steady_clock::now();
	{
		CThreadPool pool(1, "Test thread pool " STRINGIFY_ARGUMENT(__LINE__),
			abandonExplicitly ? CThreadPool::ShutdownPolicy::WaitForRunningTasks : CThreadPool::ShutdownPolicy::AbandonRunningTasks);
		pool.enqueue([started, released = release.get_future().share(), finished] {
			*started = true;
			released.wait_for(std::chrono::seconds(3)); // Bounded: a shutdown that waits fails the timing check instead of hanging
			finished->set_value();
		});
		while (!*started)
			std::this_thread::yield();

		for (int i = 0; i < 50; ++i)
			pool.enqueue([backlogRun] { ++*backlogRun; });

		if (abandonExplicitly)
			pool.abandonAllThreads();
	}
	CHECK(elapsedMs(start) < 1000);

	release.set_value();
	REQUIRE(finishedFuture.wait_for(std::chrono::seconds(5)) == std::future_status::ready);
	REQUIRE(*backlogRun == 0);
}

TEST_CASE("retire()", "[threadpool]")
{
	// A single-thread pool has one lane, so enqueue order is execution order - the only way to deterministically
	// place tasks behind a running one.
	SECTION("Removes queued tasks with the tag, keeps others")
	{
		std::atomic_bool blockerStarted{ false };
		std::atomic_int taggedRun{ 0 }, untaggedRun{ 0 };
		CThreadPool pool(1, "Test thread pool " STRINGIFY_ARGUMENT(__LINE__));

		pool.enqueue([&blockerStarted] {
			blockerStarted = true;
			std::this_thread::sleep_for(std::chrono::milliseconds(300));
		});
		while (!blockerStarted)
			std::this_thread::yield();

		static constexpr uint64_t tag = 7;
		for (int i = 0; i < 5; ++i)
			pool.enqueue([&taggedRun] { ++taggedRun; }, tag);
		std::vector<std::future<void>> untaggedFutures;
		for (int i = 0; i < 3; ++i)
			untaggedFutures.push_back(pool.enqueueWithFuture([&untaggedRun] { ++untaggedRun; }));

		pool.retire(tag);
		// The contract: after retire() returns, no tagged task is running or queued. A task already popped before
		// retirement may have started and been waited out, so assert stability rather than assuming none ran.
		const int taggedAtReturn = taggedRun;

		for (auto& f : untaggedFutures)
			f.get();
		REQUIRE(untaggedRun == 3);
		REQUIRE(taggedRun == taggedAtReturn);
	}

	SECTION("Waits out an in-flight task with the tag")
	{
		std::atomic_bool taskStarted{ false }, taskFinished{ false };
		CThreadPool pool(1, "Test thread pool " STRINGIFY_ARGUMENT(__LINE__));

		static constexpr uint64_t tag = 42;
		pool.enqueue([&taskStarted, &taskFinished] {
			taskStarted = true;
			std::this_thread::sleep_for(std::chrono::milliseconds(300));
			taskFinished = true;
		}, tag);
		while (!taskStarted)
			std::this_thread::yield();

		pool.retire(tag);
		REQUIRE(taskFinished == true);
	}

	SECTION("Waits for the captures of an in-flight task to be destroyed")
	{
		std::atomic_bool taskStarted{ false }, captureDestroyed{ false };
		CThreadPool pool(1, "Test thread pool " STRINGIFY_ARGUMENT(__LINE__));

		std::shared_ptr<int> slowToDestroy{ new int{ 0 }, [&captureDestroyed](const int* value) {
			std::this_thread::sleep_for(std::chrono::milliseconds(300));
			delete value;
			captureDestroyed = true;
		} };

		static constexpr uint64_t tag = 43;
		pool.enqueue([&taskStarted, slowToDestroy = std::move(slowToDestroy)] { taskStarted = true; }, tag);
		while (!taskStarted)
			std::this_thread::yield();

		pool.retire(tag);
		REQUIRE(captureDestroyed == true);
	}
}

TEST_CASE("retire() on a busy multi-thread pool", "[threadpool]")
{
	// The single-thread retire() tests pin the contract deterministically. This checks the other half under a
	// contended, work-stealing backlog: no tagged task may run after retire() returns.
	std::atomic_bool retired{ false };
	std::atomic_int taggedRunAfterRetire{ 0 };
	CThreadPool pool(4, "Test thread pool " STRINGIFY_ARGUMENT(__LINE__));
	pool.waitUntilStarted();

	static constexpr uint64_t tag = 13;
	std::vector<std::future<void>> untaggedFutures;
	for (int i = 0; i < 200; ++i)
	{
		pool.enqueue([&retired, &taggedRunAfterRetire] {
			if (retired)
				++taggedRunAfterRetire;
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}, tag);
		untaggedFutures.push_back(pool.enqueueWithFuture([] { std::this_thread::sleep_for(std::chrono::milliseconds(1)); }));
	}

	pool.retire(tag); // Lands while the backlog is deep and all 4 workers are mid-task
	retired = true;

	for (auto& f : untaggedFutures)
		f.get();
	REQUIRE(taggedRunAfterRetire == 0);
}

TEST_CASE("retire() removes queued tasks from every lane without waiting for busy workers", "[threadpool]")
{
	static constexpr int laneCount = 4;
	static constexpr uint64_t finishedTag = 31;
	static constexpr uint64_t queuedTag = 32;
	std::promise<void> releaseBlockers;
	const auto blockersRelease = releaseBlockers.get_future().share();
	std::atomic_int blockersStarted{ 0 }, taggedRun{ 0 }, untaggedRun{ 0 };
	CThreadPool pool(laneCount, "Test thread pool " STRINGIFY_ARGUMENT(__LINE__));

	pool.enqueueWithFuture([] {}, finishedTag).get();
	for (int i = 0; i < laneCount; ++i)
	{
		pool.enqueue([&blockersStarted, blockersRelease] {
			++blockersStarted;
			blockersRelease.wait();
		});
	}
	while (blockersStarted < laneCount)
		std::this_thread::yield();

	// The lanes are filled in turn, so each gets two tasks of both kinds
	for (int i = 0; i < 2 * laneCount; ++i)
		pool.enqueue([&taggedRun] { ++taggedRun; }, queuedTag);
	for (int i = 0; i < 2 * laneCount; ++i)
		pool.enqueue([&untaggedRun] { ++untaggedRun; });

	auto retirement = std::async(std::launch::async, [&pool] {
		pool.retire(finishedTag);
		pool.retire(queuedTag);
	});
	const bool retiredWhileWorkersWereBusy = retirement.wait_for(std::chrono::seconds(2)) == std::future_status::ready;
	const size_t queueLengthAfterRetirement = pool.queueLength();

	// Always release the workers before asserting, so a failing implementation can still tear down cleanly.
	releaseBlockers.set_value();
	retirement.get();
	pool.finishAllThreads(true);

	REQUIRE(retiredWhileWorkersWereBusy);
	REQUIRE(queueLengthAfterRetirement == 2 * laneCount);
	REQUIRE(taggedRun == 0);
	REQUIRE(untaggedRun == 2 * laneCount);
}

TEST_CASE("Destroying a queued task's captures can enqueue into the same lane", "[threadpool]")
{
	// Co-owned by the blocker, which can outlive the pool in the abandoning section
	const auto blockerStarted = std::make_shared<std::atomic_bool>(false);
	std::promise<void> releaseBlocker;
	std::atomic_int taskRun{ 0 }, enqueuedByCaptureRun{ 0 };
	CThreadPool pool(1, "Test thread pool " STRINGIFY_ARGUMENT(__LINE__));

	pool.enqueue([blockerStarted, release = releaseBlocker.get_future().share()] {
		*blockerStarted = true;
		release.wait();
	});
	while (!*blockerStarted)
		std::this_thread::yield();

	const auto enqueueTasks = [&](uint64_t tag) {
		for (int i = 0; i < 2; ++i)
		{
			std::shared_ptr<void> enqueuesWhenDestroyed{ nullptr, [&pool, &enqueuedByCaptureRun](void*) {
				pool.enqueue([&enqueuedByCaptureRun] { ++enqueuedByCaptureRun; });
			} };
			pool.enqueue([&taskRun, capture = std::move(enqueuesWhenDestroyed)] { ++taskRun; }, tag);
		}
	};

	SECTION("retire()")
	{
		static constexpr uint64_t tag = 51;
		enqueueTasks(tag);
		pool.retire(tag);
		CHECK(pool.queueLength() == 2);

		releaseBlocker.set_value();
		pool.finishAllThreads(true);
		CHECK(taskRun == 0);
		REQUIRE(enqueuedByCaptureRun == 2);
	}

	SECTION("retire() has already reduced the queue length then")
	{
		static constexpr uint64_t tag = 52;
		size_t queueLengthDuringDestruction = 1000;
		std::shared_ptr<void> recordsQueueLength{ nullptr, [&pool, &queueLengthDuringDestruction](void*) {
			queueLengthDuringDestruction = pool.queueLength();
		} };
		pool.enqueue([capture = std::move(recordsQueueLength)] {}, tag);
		pool.retire(tag);
		releaseBlocker.set_value();
		REQUIRE(queueLengthDuringDestruction == 0);
	}

	SECTION("finishAllThreads(true)")
	{
		releaseBlocker.set_value();
		pool.finishAllThreads(false);
		enqueueTasks(0); // With no worker left, only the drain below can run them
		pool.finishAllThreads(true);
		CHECK(taskRun == 2);
		REQUIRE(enqueuedByCaptureRun == 2);
	}

	SECTION("abandonAllThreads()")
	{
		enqueueTasks(0);
		pool.abandonAllThreads();
		releaseBlocker.set_value();
		CHECK(pool.queueLength() == 0);
		CHECK(taskRun == 0);
		REQUIRE(enqueuedByCaptureRun == 0);
	}
}

TEST_CASE("abandonAllThreads() destroys a task enqueued into a lane that it already emptied", "[threadpool]")
{
	// Co-owned by the blockers, which can outlive the pool
	const auto blockersStarted = std::make_shared<std::atomic_int>(0);
	std::promise<void> releaseBlockers;
	const auto blockersRelease = releaseBlockers.get_future().share();
	auto token = std::make_shared<int>(0);
	const std::weak_ptr<int> lastTaskToken = token;
	CThreadPool pool(2, "Test thread pool " STRINGIFY_ARGUMENT(__LINE__));

	for (int i = 0; i < 2; ++i)
	{
		pool.enqueue([blockersStarted, blockersRelease] {
			++*blockersStarted;
			blockersRelease.wait();
		});
	}
	while (*blockersStarted < 2)
		std::this_thread::yield();

	// The lanes are filled in turn: destroying the task in the second lane enqueues the last one into the first lane
	std::shared_ptr<void> enqueuesLast{ nullptr, [&pool, token = std::move(token)](void*) mutable {
		pool.enqueue([token = std::move(token)] {});
	} };
	pool.enqueue([] {});
	pool.enqueue([capture = std::move(enqueuesLast)] {});

	pool.abandonAllThreads();
	const bool lastTaskDestroyed = lastTaskToken.expired();
	const size_t queueLengthAfterAbandoning = pool.queueLength();
	releaseBlockers.set_value();
	CHECK(queueLengthAfterAbandoning == 0);
	REQUIRE(lastTaskDestroyed);
}

TEST_CASE("Tasks enqueued while the pool is being destroyed are destroyed too", "[threadpool]")
{
	auto pool = std::make_unique<CThreadPool>(2, "Test thread pool " STRINGIFY_ARGUMENT(__LINE__));
	pool->finishAllThreads(false); // No worker is left to run the tasks

	auto token = std::make_shared<int>(0);
	const std::weak_ptr<int> lastTaskToken = token;
	// Destroying the first task enqueues the second into the other lane, and destroying that one enqueues the last into the first lane
	std::shared_ptr<void> enqueuesLast{ nullptr, [pool = pool.get(), token = std::move(token)](void*) mutable {
		pool->enqueue([token = std::move(token)] {});
	} };
	std::shared_ptr<void> enqueuesSecond{ nullptr, [pool = pool.get(), capture = std::move(enqueuesLast)](void*) mutable {
		pool->enqueue([capture = std::move(capture)] {});
	} };
	pool->enqueue([capture = std::move(enqueuesSecond)] {});

	pool.reset();
	REQUIRE(lastTaskToken.expired());
}

TEST_CASE("retire() waits only for the matching tag", "[threadpool]")
{
	CThreadPool pool(2, "Test thread pool " STRINGIFY_ARGUMENT(__LINE__));
	std::promise<void> releaseRetiredTask, releaseUnrelatedTask;
	auto retiredTaskRelease = releaseRetiredTask.get_future().share();
	auto unrelatedTaskRelease = releaseUnrelatedTask.get_future().share();
	std::atomic_bool retiredTaskStarted{ false }, unrelatedTaskStarted{ false };

	static constexpr uint64_t retiredTag = 17;
	static constexpr uint64_t unrelatedTag = 18;
	pool.enqueue([&retiredTaskStarted, retiredTaskRelease] {
		retiredTaskStarted = true;
		retiredTaskRelease.wait();
	}, retiredTag);
	pool.enqueue([&unrelatedTaskStarted, unrelatedTaskRelease] {
		unrelatedTaskStarted = true;
		unrelatedTaskRelease.wait();
	}, unrelatedTag);

	while (!retiredTaskStarted || !unrelatedTaskStarted)
		std::this_thread::yield();

	auto retirement = std::async(std::launch::async, [&pool] { pool.retire(retiredTag); });
	releaseRetiredTask.set_value();
	const bool retiredWhileUnrelatedTaskWasStillRunning = retirement.wait_for(std::chrono::seconds(2)) == std::future_status::ready;

	// Always release the unrelated worker before asserting, so a failing implementation can still tear down cleanly.
	releaseUnrelatedTask.set_value();
	retirement.get();
	pool.retire(unrelatedTag);
	REQUIRE(retiredWhileUnrelatedTaskWasStillRunning);
}

TEST_CASE("finishAllThreads(true) completes the queued backlog", "[threadpool]")
{
	std::atomic_int counter{ 0 };
	CThreadPool pool(4, "Test thread pool " STRINGIFY_ARGUMENT(__LINE__));
	for (int i = 0; i < 200; ++i)
		pool.enqueue([&counter] { ++counter; });

	pool.finishAllThreads(true);
	REQUIRE(counter == 200);
}

TEST_CASE("finishAllThreads(true) completes tasks spawned during the drain", "[threadpool]")
{
	// The fan-out keeps enqueuing child tasks onto arbitrary lanes while the pool shuts down. A drain that closed
	// lanes one at a time would orphan children that landed on an already-closed lane; the central drain must run
	// every node. Deliberately no waitUntilStarted(), so shutdown races the still-expanding tree. Needs >= 2 workers
	// (a single-lane pool cannot orphan) and is timing-sensitive by nature, like the [stealing] tests.
	std::atomic_int counter{ 0 };
	CThreadPool pool(4, "Test thread pool " STRINGIFY_ARGUMENT(__LINE__));

	static constexpr int depth = 12;
	static constexpr int expected = (1 << (depth + 1)) - 1; // node count of the full binary tree
	pool.enqueue([&pool, &counter] { runFanOutTask(pool, counter, depth); });

	pool.finishAllThreads(true);
	REQUIRE(counter == expected);
}

TEST_CASE("maxWorkersCount reports the configured worker count", "[threadpool]")
{
	CThreadPool pool(3, "Test thread pool " STRINGIFY_ARGUMENT(__LINE__));
	REQUIRE(pool.maxWorkersCount() == 3);
}

TEST_CASE("retire() of a tag that was never used is a prompt no-op", "[threadpool]")
{
	CThreadPool pool(4, "Test thread pool " STRINGIFY_ARGUMENT(__LINE__));
	pool.waitUntilStarted();

	static constexpr uint64_t usedTag = 5;
	std::atomic_int unrelatedRun{ 0 };
	pool.enqueue([&unrelatedRun] { ++unrelatedRun; }, usedTag);

	const auto start = std::chrono::steady_clock::now();
	pool.retire(999); // Unknown tag: hits the "not found" early return - must not block or disturb usedTag
	CHECK(elapsedMs(start) < 500);

	pool.finishAllThreads(true);
	REQUIRE(unrelatedRun == 1);
}

TEST_CASE("A tag is reusable after it has been retired", "[threadpool]")
{
	CThreadPool pool(2, "Test thread pool " STRINGIFY_ARGUMENT(__LINE__));
	pool.waitUntilStarted();

	static constexpr uint64_t tag = 21;

	std::atomic_int firstGenRun{ 0 };
	pool.enqueueWithFuture([&firstGenRun] { ++firstGenRun; }, tag).get();
	pool.retire(tag); // Waits the task out and erases the tag's state entirely
	REQUIRE(firstGenRun == 1);

	// Re-enqueuing under the same value must create fresh (non-retired) state and run normally.
	std::atomic_int secondGenRun{ 0 };
	pool.enqueueWithFuture([&secondGenRun] { ++secondGenRun; }, tag).get();
	REQUIRE(secondGenRun == 1);

	pool.retire(tag);
}

TEST_CASE("enqueueWithFuture surfaces a throwing task as broken_promise", "[threadpool]")
{
	// The worker contains the task's exception and never fulfills the wrapper's promise, so the future observes
	// broken_promise - the contract documented in cthreadpool.h.
	CThreadPool pool(2, "Test thread pool " STRINGIFY_ARGUMENT(__LINE__));
	pool.waitUntilStarted();

	// Must not be provably always-throwing: the wrapper's set_value() would then be unreachable code (MSVC C4702)
	volatile bool taskThrows = true;
	auto future = pool.enqueueWithFuture([&taskThrows] {
		if (taskThrows)
			throw std::runtime_error("deliberate task failure");
	});

	bool threwBrokenPromise = false;
	try
	{
		future.get();
	}
	catch (const std::future_error& e)
	{
		threwBrokenPromise = e.code() == std::future_errc::broken_promise;
	}
	CHECK(threwBrokenPromise);
}

TEST_CASE("enqueue under a tag whose retire() is in progress is dropped", "[threadpool]")
{
	// While retire() is parked waiting on an already-running task of the same tag, retired == true is visible to
	// enqueue(): the racing enqueue must drop the task and return 0 (a debug build trips assert_debug_only here
	// instead). Each attempt carries its own flag, so attempts that lost the race - accepted before retired was
	// set - cannot affect the assertion on the one attempt that was actually dropped.
	CThreadPool pool(2, "Test thread pool " STRINGIFY_ARGUMENT(__LINE__));
	pool.waitUntilStarted();

	static constexpr uint64_t tag = 77;
	std::promise<void> releaseBlocker;
	auto blockerRelease = releaseBlocker.get_future().share();
	std::atomic_bool blockerStarted{ false };

	// Holds the tag's outstanding count at 1 so retire() blocks in its wait, keeping retired == true throughout.
	pool.enqueue([&blockerStarted, blockerRelease] {
		blockerStarted = true;
		blockerRelease.wait();
	}, tag);
	while (!blockerStarted)
		std::this_thread::yield();

	auto retirement = std::async(std::launch::async, [&pool] { pool.retire(tag); });

	// retire() sets retired == true almost immediately; retry until an enqueue reports the drop (returns false).
	std::shared_ptr<std::atomic_bool> droppedTaskRan;
	const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
	while (std::chrono::steady_clock::now() < deadline)
	{
		auto ran = std::make_shared<std::atomic_bool>(false);
		if (!pool.enqueue([ran] { *ran = true; }, tag))
		{
			droppedTaskRan = ran;
			break;
		}
		std::this_thread::yield();
	}
	REQUIRE(droppedTaskRan); // retire() must have presented the drop path within the deadline

	releaseBlocker.set_value();
	retirement.get();
	CHECK(*droppedTaskRan == false); // The dropped task was never scheduled, so it cannot have run
}

// Benchmark regime map - each case isolates a distinct operating regime of the pool:
// - single/multi/hyper thread: ONE producer spamming nanotasks into 1 / hw-1 / 4*hw workers. Supply-limited:
//   workers outpace the producer, park/unpark continuously, and the producer takes the notify path on nearly
//   every enqueue - a stress test of the idle machinery (and, with many workers, of the steal sweep).
// - multi-producer: concurrent enqueue() calls contending on the producer-side shared state.
// - saturated pool: a backlog is always present and workers never park - the enqueue fast path and pure
//   pop+execute throughput, with the idle machinery completely quiet.
// - parallelFor: the fork-join API in fine-grained (dispenser-bound), coarse (Darkroom image-op shape), and
//   repeated-small-batch (dispatch+join overhead) flavors.
// - task latency: one task in flight on an idle pool - the full wake-path round trip, not throughput.
// - work stealing: all heavy tasks deliberately piled onto ONE lane; drain time near the ideal parallel time
//   demonstrates stealing works, and a steal-path regression would show as an ~nWorkers-fold jump.
// The cases carry no [threadpool] tag: a spec naming any tag of a hidden case runs that case.

TEST_CASE("Benchmark - single thread", "[.][benchmark]")
{
	bench(1);
}

TEST_CASE("Benchmark - multi thread", "[.][benchmark]")
{
	const auto hw = std::thread::hardware_concurrency();
	const auto nThreads = std::max(2u, hw - 1);
	::printf("Threads: %d, hardware concurrency: %d\n", nThreads, hw);
	bench(nThreads);
}

TEST_CASE("Benchmark - hyper thread", "[.][benchmark]")
{
	const auto nThreads = 4 * std::thread::hardware_concurrency();
	::printf("Threads: %d\n", nThreads);
	bench(nThreads);
}

TEST_CASE("Benchmark - multi-producer", "[.][benchmark]")
{
	const auto hw = std::thread::hardware_concurrency();
	const uint32_t nProducers = std::max(2u, hw / 2);
	const uint32_t nWorkers = std::max(2u, hw / 2); // Producers + workers ~ hw: full contention, no oversubscription noise
	::printf("Producers: %u, workers: %u\n", nProducers, nWorkers);

	BenchWorkload workload;
	CThreadPool pool(nWorkers, "Test thread pool " STRINGIFY_ARGUMENT(__LINE__));
	pool.waitUntilStarted();

	static constexpr size_t N = 100'000; // Total across all producers - comparable to the single-producer nanotask benches

	BENCHMARK("Nanotasks") {
		workload.reset();
		const size_t perProducer = N / nProducers;
		// Producer threads are spawned per sample; their startup cost (a handful of threads) is negligible
		// against a multi-ms sample
		std::vector<std::thread> producers;
		producers.reserve(nProducers);
		for (uint32_t p = 0; p < nProducers; ++p)
		{
			producers.emplace_back([&pool, &workload, perProducer] {
				for (size_t i = 0; i < perProducer; ++i)
					pool.enqueue([&workload, i{ i * 4999 }] { ++workload.slots[i % BenchWorkload::slotCount]; });
			});
		}
		for (auto& producer : producers)
			producer.join();

		waitForCompletion(pool, workload, perProducer * nProducers);
		REQUIRE(workload.total() == perProducer * nProducers);
		return pool.queueLength();
	};
}

TEST_CASE("Benchmark - saturated pool", "[.][benchmark]")
{
	const uint32_t nWorkers = std::max(2u, std::thread::hardware_concurrency() - 1);
	// The regime the enqueue fast path is designed for: one producer outruns the drain, so a backlog builds
	// and workers never park - _idleCount pinned at 0, no notify, the idle machinery completely quiet.
	// The task duration follows from the drain rate the pool is held to, so the margin over the producer
	// (a few enqueues/us) is the same on any machine. Not integer microseconds: 3 workers would floor to a 1 us
	// task and a 3 tasks/us drain, which the producer does not reliably beat.
	constexpr double targetDrainRateTasksPerUs = 1.0;
	const double taskDurationUs = nWorkers / targetDrainRateTasksPerUs;
	const auto spinIterations = static_cast<uint32_t>(taskDurationUs * spinIterationsPerMicrosecond());
	::printf("Workers: %u, task duration: ~%.1f us\n", nWorkers, taskDurationUs);

	BenchWorkload workload;
	CThreadPool pool(nWorkers, "Test thread pool " STRINGIFY_ARGUMENT(__LINE__));
	pool.waitUntilStarted();

	static constexpr size_t N = 20'000; // A sample runs for N / targetDrainRateTasksPerUs microseconds

	BENCHMARK("Microsecond tasks") {
		workload.reset();
		for (size_t i = 0; i < N; ++i)
			pool.enqueue([&workload, spinIterations, i{ i * 4999 }] { spinFor(spinIterations); ++workload.slots[i % BenchWorkload::slotCount]; });

		REQUIRE(pool.queueLength() > 0); // The regime under test: the backlog must outlive the producer, or workers were idling after all

		waitForCompletion(pool, workload, N);
		REQUIRE(workload.total() == N);
		return pool.queueLength();
	};
}

TEST_CASE("Benchmark - parallelFor", "[.][benchmark]")
{
	const uint32_t nWorkers = std::max(2u, std::thread::hardware_concurrency() - 1);
	const uint32_t iterationsPerUs = spinIterationsPerMicrosecond();
	::printf("Workers: %u\n", nWorkers);

	BenchWorkload workload;
	CThreadPool pool(nWorkers, "Test thread pool " STRINGIFY_ARGUMENT(__LINE__));
	pool.waitUntilStarted();

	// Nano-indices: the shared dispenser (the nextIndex/completedCount fetch_adds) IS the workload
	BENCHMARK("Fine-grained: 100k nano indices") {
		workload.reset();
		pool.parallelFor(100'000, [&workload](size_t i) { ++workload.slots[(i * 4999) % BenchWorkload::slotCount]; });
		REQUIRE(workload.total() == 100'000);
		return workload.total();
	};

	// The Darkroom image-op shape: few indices, heavy work; pool overhead should vanish into the work
	const uint32_t coarseSpinIterations = 200 * iterationsPerUs;
	BENCHMARK("Coarse: 4x workers indices, ~200us each") {
		pool.parallelFor(size_t{ 4 } * nWorkers, [coarseSpinIterations](size_t) { spinFor(coarseSpinIterations); });
		return coarseSpinIterations;
	};

	// Repeated fork-join of the smallest useful batch - dispatch+join overhead paid 500 times per sample
	const uint32_t smallSpinIterations = 5 * iterationsPerUs;
	BENCHMARK("Fork-join x500: count == workers, ~5us each") {
		for (int rep = 0; rep < 500; ++rep)
			pool.parallelFor(nWorkers, [smallSpinIterations](size_t) { spinFor(smallSpinIterations); });
		return smallSpinIterations;
	};
}

TEST_CASE("Benchmark - task latency", "[.][benchmark]")
{
	// Latency, not throughput: one task in flight at a time on an otherwise idle pool. Every iteration pays the
	// full wake path - notify, worker wakes from the condvar, pop, run, promise fulfilled, caller resumes. The
	// interactive shape (a UI action posting one job) that the throughput benches hide entirely.
	CThreadPool pool(std::max(2u, std::thread::hardware_concurrency() - 1), "Test thread pool " STRINGIFY_ARGUMENT(__LINE__));
	pool.waitUntilStarted();

	BENCHMARK("1000 single-task round trips") {
		for (int i = 0; i < 1000; ++i)
			pool.enqueueWithFuture([] {}).get();
		return pool.queueLength();
	};
}

TEST_CASE("Benchmark - work stealing", "[.][benchmark]")
{
	// enqueue() assigns lanes round-robin with stride 1, so a heavy task posted every nWorkers-th enqueue lands
	// on the SAME lane every time: all the heavy work piles onto one victim lane, and once the trivial fillers
	// vanish, the only source of work for the other nWorkers-1 workers is stealing the victim's backlog.
	// Expected drain time ~ the ideal parallel time, nRounds * heavyDuration / nWorkers; a degraded steal path
	// would serialize the victim lane instead: ~nRounds * heavyDuration, i.e. an nWorkers-fold jump.
	const uint32_t nWorkers = std::max(2u, std::thread::hardware_concurrency() - 1);
	static constexpr uint32_t nRounds = 60;
	static constexpr uint32_t heavyDurationUs = 2000;
	const uint32_t heavySpinIterations = heavyDurationUs * spinIterationsPerMicrosecond();
	::printf("Workers: %u, ideal drain: ~%u ms, serialized (no stealing) drain: ~%u ms\n",
		nWorkers, nRounds * heavyDurationUs / nWorkers / 1000, nRounds * heavyDurationUs / 1000);

	BenchWorkload workload;
	CThreadPool pool(nWorkers, "Test thread pool " STRINGIFY_ARGUMENT(__LINE__));
	pool.waitUntilStarted();

	BENCHMARK("All heavy tasks on one lane") {
		workload.reset();
		for (uint32_t round = 0; round < nRounds; ++round)
		{
			pool.enqueue([&workload, heavySpinIterations] { spinFor(heavySpinIterations); ++workload.slots[0]; });
			for (uint32_t filler = 1; filler < nWorkers; ++filler)
				pool.enqueue([&workload, filler] { ++workload.slots[filler % BenchWorkload::slotCount]; });
		}
		waitForCompletion(pool, workload, nRounds * nWorkers);
		REQUIRE(workload.total() == nRounds * nWorkers);
		return pool.queueLength();
	};
}
