#include "compiler/compiler_warnings_control.h"

DISABLE_COMPILER_WARNINGS
#include "3rdparty/catch2/catch.hpp"
RESTORE_COMPILER_WARNINGS

#include "threading/call_and_wait.h"

#include <chrono>
#include <memory>
#include <string>
#include <thread>
#include <utility>

using namespace std::chrono_literals;

TEST_CASE("callAndWait returns the value a callback delivers on another thread after start returned", "[callAndWait]")
{
	std::thread worker;
	const int value = callAndWait<int>([&worker](auto onDone) {
		worker = std::thread{ [onDone = std::move(onDone)] {
			std::this_thread::sleep_for(20ms);
			onDone(42);
		} };
	});
	worker.join();
	CHECK(value == 42);
}

TEST_CASE("callAndWait returns the value of a callback called inside start", "[callAndWait]")
{
	CHECK(callAndWait<std::string>([](auto onDone) { onDone(std::string{ "done" }); }) == "done");
}

TEST_CASE("callAndWait passes a move-only value through", "[callAndWait]")
{
	const std::unique_ptr<int> value = callAndWait<std::unique_ptr<int>>([](auto onDone) { onDone(std::make_unique<int>(7)); });
	REQUIRE(value);
	CHECK(*value == 7);
}
