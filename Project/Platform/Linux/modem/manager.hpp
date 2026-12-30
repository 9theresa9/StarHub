#pragma once
#include "Platform/Linux/os/bounded_queue.hpp"
#include "Platform/Linux/os/settings.hpp"
#include "RTE/ports.hpp"
#include <thread>

namespace cp { class Runtime; }
namespace cp::host {
/** @brief 系统总线操作仅在工作线程执行。主循环最多允许一个在途探测。 */
class Manager {
	struct Request {
		bool awake, activate;
	};
	BoundedQueue<Request, 1> requests;
	BoundedQueue<Radio, 1> results;
	bool busy = false, awake = false;
	unsigned last_attempt = 0;
	Millis next = 0;
	std::jthread worker;
public:
	explicit Manager(const ModemConfig &config);
	~Manager();
	void update(Runtime &rt);
};
}
