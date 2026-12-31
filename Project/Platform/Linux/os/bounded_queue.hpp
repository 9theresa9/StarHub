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
	mutable std::mutex mutex;
	std::condition_variable ready;
	std::size_t first = 0, used = 0, high_water = 0, rejected = 0;
	bool closed = false;
	/** @brief 持锁移动队头，保持先进先出。
	 * @return 队列为空时返回空
	 */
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
	/** @brief 查询从创建至今的最大排队数量。
	 * @return 未被消费者取走的元素峰值，不含正在处理的任务
	 */
	std::size_t peak() const
	{
		std::lock_guard lock(mutex);
		return high_water;
	}

	/** @brief 返回已关闭或已满导致的拒绝次数。
	 * @return 进程生命周期内的累计拒绝数
	 */
	std::size_t refusals() const
	{
		std::lock_guard lock(mutex);
		return rejected;
	}

	/** @brief 不等待空位，成功时唤醒一个消费者。
	 * @param[in] value 按值接管任务，允许移交独占资源
	 * @return 队列已满或已关闭时返回假
	 */
	bool push(T value)
	{
		std::lock_guard lock(mutex);
		if (closed || used == Capacity) {
			++rejected;
			return false;
		}
		slots[(first + used) % Capacity] = std::move(value);
		++used;
		if (used > high_water) {
			high_water = used;
		}
		ready.notify_one();
		return true;
	}

	/** @brief 仅工作线程可阻塞等待任务。
	 * @return 关闭且排空时返回空
	 */
	std::optional<T> pop()
	{
		std::unique_lock lock(mutex);
		ready.wait(lock, [&] { return closed || used != 0; });
		return take();
	}

	/** @brief 等待至绝对期限或有任务就绪。
	 * @param[in] deadline 单调时间截止点
	 * @param[out] drained 关闭且排空时为真
	 * @return 超时或排空时返回空
	 */
	std::optional<T> pop_until(std::chrono::steady_clock::time_point deadline, bool &drained)
	{
		std::unique_lock lock(mutex);
		ready.wait_until(lock, deadline, [&] { return closed || used != 0; });
		drained = closed && !used;
		return take();
	}

	/** @brief 事件线程尝试取回结果，不等待非空。
	 * @return 就绪的任务或空
	 */
	std::optional<T> try_pop()
	{
		std::lock_guard lock(mutex);
		return take();
	}

	/** @brief 停止接收新任务并唤醒等待中的消费者。 */
	void close()
	{
		std::lock_guard lock(mutex);
		closed = true;
		ready.notify_all();
	}
};
}
