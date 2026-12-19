#pragma once

#include <memory>
#include <mutex>
#include <utility>
#include <vector>

#include <stddef.h>

// Thread-safe pool of objects that keep costly state between uses, each lent to one thread at a time
// take() lends an idle object, or a new one when none is idle. The lease gives the object back when destroyed.
// Must outlive its leases. T must be default-constructible.
template <typename T>
class CReusableObjectPool
{
public:
	class Lease
	{
	public:
		Lease(Lease&& other) noexcept : _pool{ std::exchange(other._pool, nullptr) }, _object{ std::move(other._object) } {}
		Lease& operator=(Lease&&) = delete;

		~Lease()
		{
			if (_pool)
				_pool->giveBack(std::move(_object));
		}

		[[nodiscard]] T& operator*() const noexcept { return *_object; }
		[[nodiscard]] T* operator->() const noexcept { return _object.get(); }

	private:
		friend class CReusableObjectPool;
		Lease(CReusableObjectPool& pool, std::unique_ptr<T> object) noexcept : _pool{ &pool }, _object{ std::move(object) } {}

		CReusableObjectPool* _pool;
		std::unique_ptr<T> _object;
	};

	[[nodiscard]] Lease take()
	{
		std::unique_ptr<T> object;
		{
			const std::lock_guard lock{ _mutex };
			if (!_idle.empty())
			{
				object = std::move(_idle.back());
				_idle.pop_back();
			}
		}
		return Lease{ *this, object ? std::move(object) : std::make_unique<T>() };
	}

	[[nodiscard]] size_t idleCount() const
	{
		const std::lock_guard lock{ _mutex };
		return _idle.size();
	}

private:
	// A failed push drops the object: called from a destructor
	void giveBack(std::unique_ptr<T> object) noexcept
	{
		try
		{
			const std::lock_guard lock{ _mutex };
			_idle.push_back(std::move(object));
		}
		catch (...)
		{
		}
	}

	mutable std::mutex _mutex;
	std::vector<std::unique_ptr<T>> _idle;
};
