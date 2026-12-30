#include "BSW/System/bswm.hpp"

namespace cp::bsw {
/** @brief 逻辑休眠优先于台架分组请求，唤醒后恢复各组原有请求。 */
RoutingPolicy BswM::routing() const
{
	auto policy = requested;
	policy.awake = mode != Mode::sleep;
	return policy;
}

bool BswM::request_group(std::string_view name, bool enabled)
{
	for (std::size_t i = 0; i < group_names.size(); ++i) {
		if (group_names[i] == name) {
			requested.enabled[i] = enabled;
			return true;
		}
	}
	return false;
}

bool BswM::ignition(bool on, Millis now)
{
	if (on == (mode == Mode::driving)) {
		return false;
	}
	mode = on ? Mode::driving : Mode::parked;
	sleep_at = now + 30000;
	return true;
}

void BswM::wake(Millis now)
{
	if (mode == Mode::sleep) {
		mode = Mode::parked;
	}
	sleep_at = now + 30000;
}

bool BswM::run(Millis now, bool blocked)
{
	if (mode == Mode::parked && !blocked && now >= sleep_at) {
		mode = Mode::sleep;
		return true;
	}
	return false;
}
}
