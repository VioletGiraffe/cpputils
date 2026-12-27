#pragma once

#include "assert/advanced_assert.h"
#include "compiler/compiler_warnings_control.h"
#include "container/chunked_deque.hpp"

DISABLE_COMPILER_WARNINGS
#include "3rdparty/function2/function2.hpp"
RESTORE_COMPILER_WARNINGS

#include <cstddef>
#include <exception>
#include <iterator>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>

// A thread-safe class for delayed code execution, useful for cross-thread execution / communication
// Tasks are destroyed outside the lock, so the destructors of their captures can call back into the queue.
// Such a capture needs a move constructor that leaves the source's destructor nothing to do: tasks are moved under the lock.
class CExecutionQueue
{
	static constexpr int untagged = -1;

	// Fits a this pointer and 7 64-bit values without allocating on 64-bit platforms.
	using Task = fu2::function_base<true, false, fu2::capacity_fixed<64>, true, false, void()>;

	struct QueuedTask
	{
		int tag = 0;
		Task code;
	};


public:
	enum ExecutionMode {execFirst, execAll};

	CExecutionQueue() = default;

	CExecutionQueue(const CExecutionQueue&) = delete;
	CExecutionQueue& operator=(const CExecutionQueue&) = delete;

	// After callers have prevented new operations, wait for an operation already inside the queue lock to finish.
	inline ~CExecutionQueue()
	{
		do
			clear();
		while (!_queue.empty()); // The destructors of the cleared tasks' captures can have enqueued more
	}

	// Replaces the queued task with the same tag, if any; the new task goes to the back.
	// Every tag ever used takes up memory until clear(), so that enqueuing it again allocates nothing for the tag: use a limited set of tags.
	// Replacing several tags in turn behind an older task takes up memory for every replacement, until the older task leaves the queue.
	inline void enqueue(Task code, int tag = untagged)
	{
		QueuedTask newTask{ tag, std::move(code) };
		std::lock_guard<std::mutex> locker(_queueMutex);
		if (tag == untagged)
		{
			_queue.emplace_back(std::move(newTask));
			return;
		}

		auto& queuedTask = _taggedTasks.try_emplace(tag, _queue.end()).first->second;
		if (queuedTask != _queue.end())
		{
			code = std::move(queuedTask->code); // The parameter is destroyed after the unlock
			// Before the push: when the replaced task is the last one, the new task then reuses its slot
			_queue.erase(queuedTask);
			queuedTask = _queue.end(); // The push can throw
		}

		_queue.emplace_back(std::move(newTask));
		queuedTask = std::prev(_queue.end());
	}

	// Call only after preventing new producers, otherwise what's left in the queue afterwards is arbitrary.
	inline void clear()
	{
		chunked_deque<QueuedTask> removedTasks; // Declared before the lock to be destroyed after the unlock
		std::lock_guard<std::mutex> locker(_queueMutex);
		removedTasks.swap(_queue);
		_taggedTasks.clear();
	}

	// Newly added work cannot extend an execAll() drain beyond the number of tasks pending at entry.
	inline void exec(ExecutionMode mode = execAll)
	{
		std::size_t tasksToExecute = 1;
		if (mode == execAll)
		{
			std::lock_guard<std::mutex> locker(_queueMutex);
			tasksToExecute = _queue.size();
		}

		for (; tasksToExecute > 0; --tasksToExecute)
		{
			QueuedTask queuedTask; // Not reused for the next task: tryPop() would destroy this one under the lock
			if (!tryPop(queuedTask))
				break;

			if (!queuedTask.code)
				continue;

			// Contain each task so one that throws cannot abort the rest of the batch or reach the caller's loop.
			try
			{
				queuedTask.code();
			}
			catch (const std::exception& e)
			{
				log_unconditional_r(std::string{ "Exception in a queued task: " } + e.what());
			}
			catch (...)
			{
				log_unconditional_r("Unknown exception in a queued task");
			}
		}
	}

private:
	inline bool tryPop(QueuedTask& task)
	{
		std::lock_guard<std::mutex> locker(_queueMutex);
		if (!_queue.empty())
		{
			task = std::move(_queue.front());
			_queue.pop_front();
			if (task.tag != untagged)
				_taggedTasks.find(task.tag)->second = _queue.end();

			return true;
		}

		return false;
	}

	chunked_deque<QueuedTask> _queue;
	std::unordered_map<int /* tag */, chunked_deque<QueuedTask>::iterator> _taggedTasks; // end() for a tag with no task in _queue
	std::mutex _queueMutex;
};
