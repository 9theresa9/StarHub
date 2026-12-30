#include "Platform/Linux/os/bounded_queue.hpp"
#include <cassert>
#include <thread>

int main()
{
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
