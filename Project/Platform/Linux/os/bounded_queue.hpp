#pragma once
#include <array>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <mutex>
#include <optional>
#include <utility>

namespace cp::host {
/** @brief 固定容量，生产者不等待空位。关闭后消费者排空存量并退出。 */
template<class T, std::size_t Capacity>
class BoundedQueue {
	static_assert(Capacity > 0);
	std::array<T, Capacity> slots{};
	std::mutex mutex;
	std::condition_variable ready;
	std::size_t first = 0, used = 0;
	bool closed = false;
	std::optional<T> take()
	{
		if (used == 0) {
			return {};
		}
		auto value = std::move(slots[first]);
		first = (first + 1) % Capacity;
		--used;
		return value;
	}
public:
	bool push(const T &value)
	{
		std::lock_guard lock(mutex);
		if (closed || used == Capacity) {
			return false;
		}
		slots[(first + used) % Capacity] = value;
		++used;
		ready.notify_one();
		return true;
	}

	std::optional<T> pop()
	{
		std::unique_lock lock(mutex);
		ready.wait(lock, [&] { return closed || used != 0; });
		return take();
	}

	std::optional<T> pop_until(std::chrono::steady_clock::time_point deadline, bool &drained)
	{
		std::unique_lock lock(mutex);
		ready.wait_until(lock, deadline, [&] { return closed || used != 0; });
		drained = closed && !used;
		return take();
	}

	std::optional<T> try_pop()
	{
		std::lock_guard lock(mutex);
		return take();
	}

	void close()
	{
		std::lock_guard lock(mutex);
		closed = true;
		ready.notify_all();
	}
};
}
