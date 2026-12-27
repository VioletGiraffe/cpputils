#include "compiler/compiler_warnings_control.h"

DISABLE_COMPILER_WARNINGS
#include "3rdparty/catch2/catch.hpp"
RESTORE_COMPILER_WARNINGS

#include "threading/cexecutionqueue.h"

#include <memory>
#include <random>
#include <stdexcept>
#include <thread>
#include <utility>
#include <vector>

TEST_CASE("Execution queue runs untagged tasks in FIFO order", "[executionqueue]")
{
	CExecutionQueue queue;
	std::vector<int> executionOrder;

	queue.enqueue([&executionOrder] { executionOrder.push_back(1); });
	queue.enqueue([&executionOrder] { executionOrder.push_back(2); });
	queue.enqueue([&executionOrder] { executionOrder.push_back(3); });
	queue.exec();

	const std::vector<int> expectedOrder{ 1, 2, 3 };
	REQUIRE(executionOrder == expectedOrder);
}

TEST_CASE("Replacing a tagged task moves it to the back", "[executionqueue]")
{
	CExecutionQueue queue;
	std::vector<int> executionOrder;

	queue.enqueue([&executionOrder] { executionOrder.push_back(1); }, 7);
	queue.enqueue([&executionOrder] { executionOrder.push_back(2); });
	queue.enqueue([&executionOrder] { executionOrder.push_back(3); }, 7);
	queue.exec();

	const std::vector<int> expectedOrder{ 2, 3 };
	REQUIRE(executionOrder == expectedOrder);
}

TEST_CASE("Execution queue can execute one queued task at a time", "[executionqueue]")
{
	CExecutionQueue queue;
	int executedTaskCount = 0;

	queue.enqueue([&executedTaskCount] { ++executedTaskCount; });
	queue.enqueue([&executedTaskCount] { ++executedTaskCount; });
	queue.exec(CExecutionQueue::execFirst);
	REQUIRE(executedTaskCount == 1);

	queue.exec(CExecutionQueue::execFirst);
	REQUIRE(executedTaskCount == 2);
}

TEST_CASE("Execution queue defers tasks added while executing the current batch", "[executionqueue]")
{
	CExecutionQueue queue;
	std::vector<int> executionOrder;

	queue.enqueue([&queue, &executionOrder]
	{
		executionOrder.push_back(1);
		queue.enqueue([&executionOrder] { executionOrder.push_back(3); });
	});
	queue.enqueue([&executionOrder] { executionOrder.push_back(2); });

	queue.exec();
	const std::vector<int> firstBatchExpectedOrder{ 1, 2 };
	REQUIRE(executionOrder == firstBatchExpectedOrder);

	queue.exec();
	const std::vector<int> finalExpectedOrder{ 1, 2, 3 };
	REQUIRE(executionOrder == finalExpectedOrder);
}

TEST_CASE("Execution queue preserves tagged replacement during a batch", "[executionqueue]")
{
	CExecutionQueue queue;
	std::vector<int> executionOrder;

	queue.enqueue([&queue, &executionOrder]
	{
		executionOrder.push_back(1);
		queue.enqueue([&executionOrder] { executionOrder.push_back(3); }, 7);
	});
	queue.enqueue([&executionOrder] { executionOrder.push_back(2); }, 7);

	queue.exec();
	const std::vector<int> expectedOrder{ 1, 3 };
	REQUIRE(executionOrder == expectedOrder);
}

TEST_CASE("Execution queue accepts move-only tasks", "[executionqueue]")
{
	CExecutionQueue queue;
	int result = 0;

	queue.enqueue([value = std::make_unique<int>(42), &result] { result = *value; });
	queue.exec();

	REQUIRE(result == 42);
}

TEST_CASE("Execution queue accepts tasks from multiple producer threads", "[executionqueue]")
{
	CExecutionQueue queue;
	constexpr int producerCount = 4;
	constexpr int tasksPerProducer = 100;
	int executedTaskCount = 0;
	std::vector<std::thread> producers;

	for (int producer = 0; producer < producerCount; ++producer)
	{
		producers.emplace_back([&queue, &executedTaskCount]
		{
			for (int task = 0; task < tasksPerProducer; ++task)
				queue.enqueue([&executedTaskCount] { ++executedTaskCount; });
		});
	}

	for (auto& producer : producers)
		producer.join();

	queue.exec();
	REQUIRE(executedTaskCount == producerCount * tasksPerProducer);
}

TEST_CASE("Execution queue exec() on an empty queue is a no-op", "[executionqueue]")
{
	CExecutionQueue queue;
	queue.exec(CExecutionQueue::execFirst); // Neither mode may touch the empty deque or block
	queue.exec(CExecutionQueue::execAll);
	SUCCEED();
}

TEST_CASE("Execution queue execFirst runs the oldest task first", "[executionqueue]")
{
	CExecutionQueue queue;
	std::vector<int> executionOrder;

	queue.enqueue([&executionOrder] { executionOrder.push_back(1); });
	queue.enqueue([&executionOrder] { executionOrder.push_back(2); });
	queue.enqueue([&executionOrder] { executionOrder.push_back(3); });

	queue.exec(CExecutionQueue::execFirst);
	REQUIRE(executionOrder == std::vector<int>{ 1 });
	queue.exec(CExecutionQueue::execFirst);
	REQUIRE(executionOrder == std::vector<int>{ 1, 2 });
	queue.exec(CExecutionQueue::execFirst);
	REQUIRE(executionOrder == std::vector<int>{ 1, 2, 3 });
}

TEST_CASE("Replacing a tagged task leaves a different tag untouched", "[executionqueue]")
{
	CExecutionQueue queue;
	std::vector<int> executionOrder;

	queue.enqueue([&executionOrder] { executionOrder.push_back(1); }, 7);
	queue.enqueue([&executionOrder] { executionOrder.push_back(2); }, 8);
	queue.enqueue([&executionOrder] { executionOrder.push_back(3); }, 7); // Replaces only the tag-7 task

	queue.exec();

	// Tag 8 keeps its slot; the replacement tag-7 task runs where it was re-appended, after tag 8.
	const std::vector<int> expectedOrder{ 2, 3 };
	REQUIRE(executionOrder == expectedOrder);
}

TEST_CASE("Execution queue skips an empty task rather than invoking it", "[executionqueue]")
{
	CExecutionQueue queue;
	int executedTaskCount = 0;

	queue.enqueue({}); // Default-constructed, empty task: exec() must skip it via the `if (task.code)` guard
	queue.enqueue([&executedTaskCount] { ++executedTaskCount; });

	queue.exec();
	REQUIRE(executedTaskCount == 1);
}

TEST_CASE("Execution queue isolates a throwing task and runs the rest of the batch", "[executionqueue]")
{
	// The throw is contained + logged; exec() must neither propagate it nor skip the task queued behind it.
	CExecutionQueue queue;
	int executedAfterThrow = 0;

	queue.enqueue([] { throw std::runtime_error("deliberate task failure"); });
	queue.enqueue([&executedAfterThrow] { ++executedAfterThrow; });

	queue.exec();
	REQUIRE(executedAfterThrow == 1);
}

TEST_CASE("A tag can be queued again once its task has started", "[executionqueue]")
{
	CExecutionQueue queue;
	std::vector<int> executionOrder;

	queue.enqueue([&queue, &executionOrder]
	{
		executionOrder.push_back(1);
		queue.enqueue([&executionOrder] { executionOrder.push_back(3); }, 7);
	}, 7);
	queue.enqueue([&executionOrder] { executionOrder.push_back(2); });

	queue.exec();
	REQUIRE(executionOrder == std::vector<int>{ 1, 2 });
	queue.exec();
	REQUIRE(executionOrder == std::vector<int>{ 1, 2, 3 });
}

TEST_CASE("Clearing the execution queue drops its tasks and their tags", "[executionqueue]")
{
	CExecutionQueue queue;
	std::vector<int> executionOrder;

	queue.enqueue([&executionOrder] { executionOrder.push_back(1); }, 7);
	queue.enqueue([&executionOrder] { executionOrder.push_back(2); });
	queue.clear();
	queue.exec();
	REQUIRE(executionOrder.empty());

	queue.enqueue([&executionOrder] { executionOrder.push_back(3); });
	queue.enqueue([&executionOrder] { executionOrder.push_back(4); }, 7);
	queue.exec();
	REQUIRE(executionOrder == std::vector<int>{ 3, 4 });
}

TEST_CASE("Execution queue keeps the order through random replacements and executions", "[executionqueue]")
{
	constexpr int untagged = -1;
	constexpr int tagCount = 300; // Enough for the queue to grow to several storage blocks

	CExecutionQueue queue;
	std::vector<int> executionOrder;
	std::vector<std::pair<int /* tag */, int /* id */>> expectedQueue;
	std::vector<int> expectedOrder;
	std::mt19937 random{ 42 };

	for (int id = 0; id < 20000; ++id)
	{
		const int tag = random() % 4 == 0 ? untagged : static_cast<int>(random() % tagCount);
		queue.enqueue([&executionOrder, id] { executionOrder.push_back(id); }, tag);

		if (tag != untagged)
			std::erase_if(expectedQueue, [tag](const auto& task) { return task.first == tag; });
		expectedQueue.emplace_back(tag, id);

		if (random() % 3 == 0)
		{
			queue.exec(CExecutionQueue::execFirst);
			expectedOrder.push_back(expectedQueue.front().second);
			expectedQueue.erase(expectedQueue.begin());
		}
	}

	queue.exec();
	for (const auto& task : expectedQueue)
		expectedOrder.push_back(task.second);

	REQUIRE(executionOrder == expectedOrder);
}

TEST_CASE("Destroying a task's captures can enqueue into the same queue", "[executionqueue]")
{
	std::vector<int> executionOrder;
	auto queue = std::make_unique<CExecutionQueue>();
	// Enqueues a task when the last reference to it is gone
	std::shared_ptr<void> enqueuesWhenDestroyed{ nullptr, [&executionOrder, queue = queue.get()](void*) {
		queue->enqueue([&executionOrder] { executionOrder.push_back(100); });
	} };

	SECTION("after the task was executed, with another one behind it")
	{
		queue->enqueue([&executionOrder, capture = std::move(enqueuesWhenDestroyed)] { executionOrder.push_back(1); });
		queue->enqueue([&executionOrder] { executionOrder.push_back(2); });
		queue->exec();
		CHECK(executionOrder == std::vector<int>{ 1, 2 });
		queue->exec();
		REQUIRE(executionOrder == std::vector<int>{ 1, 2, 100 });
	}

	SECTION("when the task is replaced")
	{
		queue->enqueue([&executionOrder, capture = std::move(enqueuesWhenDestroyed)] { executionOrder.push_back(1); }, 7);
		queue->enqueue([&executionOrder] { executionOrder.push_back(2); }, 7);
		queue->exec();
		REQUIRE(executionOrder == std::vector<int>{ 2, 100 });
	}

	SECTION("when the queue is cleared")
	{
		queue->enqueue([&executionOrder, capture = std::move(enqueuesWhenDestroyed)] { executionOrder.push_back(1); });
		queue->clear();
		queue->exec();
		REQUIRE(executionOrder == std::vector<int>{ 100 });
	}
}

TEST_CASE("Tasks enqueued while the execution queue is being destroyed are destroyed too", "[executionqueue]")
{
	auto queue = std::make_unique<CExecutionQueue>();
	auto token = std::make_shared<int>(0);
	const std::weak_ptr<int> lastTaskToken = token;

	// Destroying the first task enqueues the second, and destroying that one enqueues the last
	std::shared_ptr<void> enqueuesLast{ nullptr, [queue = queue.get(), token = std::move(token)](void*) mutable {
		queue->enqueue([token = std::move(token)] {});
	} };
	std::shared_ptr<void> enqueuesSecond{ nullptr, [queue = queue.get(), capture = std::move(enqueuesLast)](void*) mutable {
		queue->enqueue([capture = std::move(capture)] {});
	} };
	queue->enqueue([capture = std::move(enqueuesSecond)] {});

	queue.reset();
	REQUIRE(lastTaskToken.expired());
}
