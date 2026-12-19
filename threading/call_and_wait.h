#pragma once

#include <future>
#include <memory>
#include <utility>

// Calls start with a callback that takes a T, then blocks until the callback has been called once and returns its argument.
// start may call the callback on any thread, before or after returning; it must call it exactly once.
// The promise is shared with the callback: set_value may still be running when the wait returns and this function ends.
template <typename T, typename Start>
[[nodiscard]] T callAndWait(Start&& start)
{
	auto promise = std::make_shared<std::promise<T>>();
	std::future<T> result = promise->get_future();
	std::forward<Start>(start)([promise](T value) { promise->set_value(std::move(value)); });
	return result.get();
}
