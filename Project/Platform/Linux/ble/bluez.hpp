#pragma once
#include "Platform/Linux/os/bounded_queue.hpp"
#include "RTE/ports.hpp"
#include <string>
#include <thread>

namespace cp { class Runtime; }
namespace cp::host {
/** @brief 后台访问系统总线，在途请求最多一个，休眠前的应答不得跨唤醒生效。 */
class Bluez {
	BoundedQueue<Millis, 1> requests;
	BoundedQueue<PeripheralSample, 1> replies;
	bool busy = false, discard = false;
	Millis next = 0, backoff = 1000, sent = 0;
	std::jthread worker;
public:
	explicit Bluez(const std::string &path);
	~Bluez();
	void update(Runtime &rt);
};
}
