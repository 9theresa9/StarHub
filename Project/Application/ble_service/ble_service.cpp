#include "Application/ble_service/ble_service.hpp"

namespace cp::asw {
void BleService::observe(BleSample value, Millis now)
{
	if (suspended || !enabled) {
		return;
	}
	if (value.state == BleState::ready && (value.percent < 0 || value.percent > 100)) {
		value = {BleState::error};
	}
	if (value.state == BleState::ready) {
		++samples;
		low = value.percent <= 15 || (low && value.percent < 20);
		valid_until = now + 15000;
	} else {
		if (value.state == BleState::error) {
			++failures;
		}
		value.percent = -1;
		low = false;
	}
	latest = value;
}

void BleService::run(Millis now, bool awake)
{
	suspended = !awake;
	if (suspended) {
		latest = {};
		low = false;
	} else if (latest.state == BleState::ready && now >= valid_until) {
		observe({BleState::stale}, now);
	}
}

std::string_view BleService::state() const
{
	if (!enabled) {
		return "DISABLED";
	}
	if (suspended) {
		return "SLEEP";
	}
	switch (latest.state) {
	case BleState::offline: return "OFFLINE";
	case BleState::blocked: return "BLOCKED";
	case BleState::waiting: return "WAITING";
	case BleState::ready: return "READY";
	case BleState::stale: return "STALE";
	case BleState::error: return "ERROR";
	}
	return "ERROR";
}
}
