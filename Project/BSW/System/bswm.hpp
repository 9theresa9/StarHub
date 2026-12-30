#pragma once
#include "RTE/ports.hpp"
#include "BSW/Communication/groups.hpp"

namespace cp::bsw {
struct BswM {
	Mode mode = Mode::parked;
	Millis sleep_at = 30000, timer = 0;
	bool accessory = false, protected_supply = false;
	std::string_view source = "BOOT";
	std::uint64_t sleeps = 0, wakes = 0;
	RoutingPolicy routing() const;
	bool request_group(std::string_view name, bool enabled);
	bool ignition(bool on, Millis now);
	bool acc(bool on, Millis now);
	void supply(int mv, Millis now);
	void wake(Millis now, std::string_view reason = "OTA");
	bool run(Millis now, bool blocked, bool transmitting);
private:
	Millis trip_at = 0, recover_at = 0;
	RoutingPolicy requested;
};
}
