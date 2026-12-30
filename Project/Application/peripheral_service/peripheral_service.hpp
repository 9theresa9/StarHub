#pragma once
#include "RTE/ports.hpp"
#include <string_view>

namespace cp::asw {
/** @brief 单个授权外设的电量、失联与休眠状态。 */
class PeripheralService {
	PeripheralSample latest;
	Millis valid_until = 0;
	bool suspended = false;
public:
	bool enabled = false, simulated = false;
	bool low = false;
	unsigned samples = 0, failures = 0;
	void observe(PeripheralSample value, Millis now);
	void run(Millis now, bool awake);
	std::string_view state() const;
	int percentage() const { return latest.percent; }
};
}
