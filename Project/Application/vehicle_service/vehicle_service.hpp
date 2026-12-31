#pragma once
#include "RTE/ports.hpp"
#include <string>

namespace cp::asw {
struct Vehicle {
	VehicleData data;
	std::uint64_t invalid = 0, trip = 0, distance_units = 0;
	Millis elapsed = 0, driving_ms = 0, idle_ms = 0;
	int max_speed = 0;
	unsigned overspeeds = 0;
	std::string event_record(Event event, Millis now, Mode mode, unsigned active_faults) const;
	void invalidate();
	void invalidate(const SignalMask &roles);
	std::optional<bool> inside;
	void receive(Sample sample, Millis now, Outputs &out);
	void locate(Position fix, Millis now, Outputs &out);
	void configure(Fence value);
	void motion(Acceleration sample, Outputs &out);
	void supply(int mv, Outputs &out);
	void start_trip(Millis now);
	void run(Millis now, Mode mode, Outputs &out);
private:
	Millis speed_until = 0, soc_until = 0, charge_until = 0, fix_until = 0;
	Millis start = 0, integrated = 0, high_at = 0;
	bool high_latched = false;
	unsigned invalid_mask = 0;
	std::optional<Fence> fence;
};
}
