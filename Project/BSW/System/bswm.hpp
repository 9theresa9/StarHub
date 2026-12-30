#pragma once
#include "RTE/ports.hpp"
#include "BSW/Communication/groups.hpp"

namespace cp::bsw {
struct BswM {
	Mode mode = Mode::parked;
	Millis sleep_at = 30000;
	RoutingPolicy routing() const;
	bool request_group(std::string_view name, bool enabled);
	bool ignition(bool on, Millis now);
	void wake(Millis now);
	bool run(Millis now, bool blocked);
private:
	RoutingPolicy requested;
};
}
