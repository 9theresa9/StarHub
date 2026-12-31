#include "Platform/Linux/os/bounded_queue.hpp"
#include <cassert>
#include <thread>
#include <memory>

/** @brief 核对饱和、关闭排空、历史峰值和并发队头顺序。
 * @return 断言通过时返回零
 */
int main()
{
	cp::host::BoundedQueue<unsigned, 2> small;
	assert(small.peak() == 0 && small.push(1) && small.push(2) && !small.push(3));
	assert(small.refusals() == 1);
	cp::host::BoundedQueue<std::unique_ptr<unsigned>, 1> owned;
	auto sample = std::make_unique<unsigned>(17);
	assert(owned.push(std::move(sample)) && !sample);
	assert(**owned.try_pop() == 17);
	small.close();
	assert(small.pop() == 1 && small.pop() == 2 && !small.pop() && small.peak() == 2);
	cp::host::BoundedQueue<unsigned, 32> queue;
	constexpr unsigned count = 5000;
	std::thread consumer([&] {
		unsigned expected = 0;
		while (auto entry = queue.pop()) {
			assert(*entry == expected++);
		}
		assert(expected == count);
	});
	for (unsigned i = 0; i != count; ++i) {
		while (!queue.push(i)) {
			std::this_thread::yield();
		}
	}
	queue.close();
	consumer.join();
	assert(!queue.push(0));
	assert(!queue.pop());
	return 0;
}
