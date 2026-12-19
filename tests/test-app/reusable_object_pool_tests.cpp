#include "compiler/compiler_warnings_control.h"

DISABLE_COMPILER_WARNINGS
#include "3rdparty/catch2/catch.hpp"
RESTORE_COMPILER_WARNINGS

#include "threading/creusableobjectpool.h"

#include <atomic>
#include <thread>
#include <utility>
#include <vector>

namespace {

struct Counted
{
	Counted() { ++constructed; }
	static inline std::atomic<int> constructed = 0;
	int uses = 0;
};

} // namespace

TEST_CASE("CReusableObjectPool lends the object a destroyed lease gave back", "[CReusableObjectPool]")
{
	Counted::constructed = 0;
	CReusableObjectPool<Counted> pool;
	const Counted* first = nullptr;
	{
		const auto lease = pool.take();
		first = &*lease;
		CHECK(pool.idleCount() == 0);
	}
	CHECK(pool.idleCount() == 1);
	const auto again = pool.take();
	CHECK(&*again == first);
	CHECK(Counted::constructed == 1);
}

TEST_CASE("CReusableObjectPool makes a new object while every one is lent", "[CReusableObjectPool]")
{
	Counted::constructed = 0;
	CReusableObjectPool<Counted> pool;
	{
		const auto a = pool.take();
		const auto b = pool.take();
		CHECK(&*a != &*b);
		CHECK(Counted::constructed == 2);
	}
	CHECK(pool.idleCount() == 2);
}

TEST_CASE("CReusableObjectPool gives an object back once from a moved lease", "[CReusableObjectPool]")
{
	CReusableObjectPool<Counted> pool;
	{
		auto lease = pool.take();
		const auto moved = std::move(lease);
		moved->uses = 1;
	}
	CHECK(pool.idleCount() == 1);
	CHECK(pool.take()->uses == 1);
}

TEST_CASE("CReusableObjectPool lends each object to one thread at a time", "[CReusableObjectPool]")
{
	CReusableObjectPool<Counted> pool;
	std::atomic<bool> sharedUse = false;
	std::vector<std::thread> threads;
	for (int t = 0; t < 4; ++t)
	{
		threads.emplace_back([&] {
			for (int i = 0; i < 1000; ++i)
			{
				const auto lease = pool.take();
				if (++lease->uses != 1)
					sharedUse = true;
				--lease->uses;
			}
		});
	}
	for (std::thread& thread : threads)
		thread.join();
	CHECK(!sharedUse);
	CHECK(pool.idleCount() <= 4);
}
