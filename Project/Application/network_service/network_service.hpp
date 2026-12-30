#pragma once
#include "RTE/ports.hpp"
#include <string_view>

namespace cp::asw {
/** @brief 只管理蜂窝承载。IP 建链和云端业务登录分别确认。 */
class Network {
	bool dialing = false, suspended = false;
	Millis deadline = 0, next = 0, backoff = 1000, expires = 0;
	void retry(Millis now);
public:
	Radio radio;
	bool enabled = false, simulated = false, connected = false, weak = false;
	unsigned attempts = 0, failures = 0;
	void observe(Radio report, Millis now);
	void run(Millis now, bool awake);
	bool dial_requested() const { return dialing; }
	Millis retry_at() const { return next; }
	std::string_view state() const;
};
}
