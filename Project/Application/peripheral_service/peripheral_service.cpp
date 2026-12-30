#include "Application/peripheral_service/peripheral_service.hpp"

namespace cp::asw {
void PeripheralService::observe(PeripheralSample value, Millis now)
{
	if (suspended || !enabled) {
		return;
	}
	if (value.state == PeripheralState::ready && (value.percent < 0 || value.percent > 100)) {
		value = {PeripheralState::error};
	}
	if (value.state == PeripheralState::ready) {
		++samples;
		low = value.percent <= 15 || (low && value.percent < 20);
		valid_until = now + 15000;
	} else {
		if (value.state == PeripheralState::error) {
			++failures;
		}
		value.percent = -1;
		low = false;
	}
	latest = value;
}

void PeripheralService::run(Millis now, bool awake)
{
	suspended = !awake;
	if (suspended) {
		latest = {};
		low = false;
	} else if (latest.state == PeripheralState::ready && now >= valid_until) {
		observe({PeripheralState::stale}, now);
	}
}

std::string_view PeripheralService::state() const
{
	if (!enabled) {
		return "DISABLED";
	}
	if (suspended) {
		return "SLEEP";
	}
	switch (latest.state) {
	case PeripheralState::offline: return "OFFLINE";
	case PeripheralState::blocked: return "BLOCKED";
	case PeripheralState::waiting: return "WAITING";
	case PeripheralState::ready: return "READY";
	case PeripheralState::stale: return "STALE";
	case PeripheralState::error: return "ERROR";
	}
	return "ERROR";
}
}
