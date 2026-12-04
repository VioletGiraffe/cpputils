#ifdef _WIN32
#include "compiler/compiler_warnings_control.h"

DISABLE_COMPILER_WARNINGS
#include "3rdparty/catch2/catch.hpp"
RESTORE_COMPILER_WARNINGS

#include "system/primaryinstancechannel.hpp"

#include <array>
#include <optional>
#include <string>
#include <vector>

using namespace std::chrono_literals;

namespace {

// Unique per run, so no other process or test holds the name
std::wstring testKey(const wchar_t* testName)
{
	return std::wstring{ L"cpputils-test-" } + testName + L'-' + std::to_wstring(GetCurrentProcessId());
}

void dispatchPendingMessages()
{
	MSG message;
	while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE))
		DispatchMessageW(&message);
}

} // namespace

TEST_CASE("The first channel with a key is primary and receives what a later one sends", "[system]")
{
	const std::wstring key = testKey(L"send");
	PrimaryInstanceChannel primary{ key };
	REQUIRE(primary.isPrimary());
	std::vector<std::vector<std::byte>> received;
	primary.receiveMessages([&](std::vector<std::byte> message) { received.push_back(std::move(message)); });

	const PrimaryInstanceChannel secondary{ key };
	REQUIRE_FALSE(secondary.isPrimary());
	const std::array message{ std::byte{ 1 }, std::byte{ 2 }, std::byte{ 3 } };
	REQUIRE(secondary.sendToPrimary(message, 1s));

	// Delivered from the message loop: this thread owns the window, so the send ran the window procedure directly
	CHECK(received.empty());
	dispatchPendingMessages();
	REQUIRE(received.size() == 1);
	CHECK(received.front() == std::vector<std::byte>(message.begin(), message.end()));
}

TEST_CASE("A secondary stops waiting once the primary is gone", "[system]")
{
	const std::wstring key = testKey(L"gone");
	std::optional<PrimaryInstanceChannel> primary{ std::in_place, key };
	REQUIRE(primary->isPrimary());
	const PrimaryInstanceChannel secondary{ key };
	primary.reset();

	const auto start = std::chrono::steady_clock::now();
	CHECK_FALSE(secondary.sendToPrimary({}, 10s));
	CHECK(std::chrono::steady_clock::now() - start < 1s);
}

TEST_CASE("A channel is primary once the previous primary is gone", "[system]")
{
	const std::wstring key = testKey(L"again");
	{
		const PrimaryInstanceChannel first{ key };
		REQUIRE(first.isPrimary());
	}
	const PrimaryInstanceChannel second{ key };
	CHECK(second.isPrimary());
}
#endif
