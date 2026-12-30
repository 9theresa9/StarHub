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
	wake(now, on ? "IGN" : "PARK");
	mode = on ? Mode::driving : Mode::parked;
	return true;
}

bool BswM::acc(bool on, Millis now)
{
	if (on && protected_supply) {
		return false;
	}
	if (accessory != on) {
		accessory = on;
		wake(now, "ACC");
	}
	return true;
}

/** @brief 合成 12V 台架。异常和恢复分别计时，重复采样不延长去抖。 */
void BswM::supply(int mv, Millis now)
{
	if (mv < 9000 || mv > 16000) {
		if (!trip_at && !protected_supply) {
			trip_at = now + 2000;
		}
	} else {
		trip_at = 0;
	}
	if (protected_supply && mv >= 10000 && mv <= 15500) {
		if (!recover_at) {
			recover_at = now + 5000;
		}
	} else {
		recover_at = 0;
	}
}

void BswM::wake(Millis now, std::string_view reason)
{
	if (mode == Mode::sleep) {
		mode = Mode::parked;
		++wakes;
	}
	source = reason;
	sleep_at = now + 30000;
}

bool BswM::run(Millis now, bool blocked, bool transmitting)
{
	if (trip_at && now >= trip_at) {
		protected_supply = true;
		trip_at = 0;
	}
	if (recover_at && now >= recover_at) {
		protected_supply = false;
		recover_at = 0;
		if (accessory) {
			wake(now, "RESTORE");
		}
	}
	if (timer && now >= timer) {
		timer = 0;
		if (!protected_supply && mode == Mode::sleep) {
			wake(now, "TIMER");
		}
	}
	if (mode != Mode::parked || blocked) {
		return false;
	}
	if (!protected_supply && (accessory || now < sleep_at || (transmitting && now - sleep_at < 5000))) {
		return false;
	}
	mode = Mode::sleep;
	++sleeps;
	return true;
}
}
