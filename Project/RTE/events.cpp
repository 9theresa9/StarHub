#include "RTE/runtime.hpp"
#include <sstream>

namespace cp {
void Runtime::publish(Event event)
{
	static constexpr std::array labels{"VEHICLE","BATTERY","ALARM","POSITION","ENTER","EXIT",
					   "IMPACT","MOTION","PERIODIC","POWER","SOS","CHARGING","SUPPLY"};
	const auto &d = vehicle.data;
	std::ostringstream msg;
	msg << labels.at(static_cast<unsigned>(event)) << " ms=" << now
	    << " power=" << static_cast<int>(power.mode) << " speed=" << d.speed.value_or(-1)
	    << " soc=" << d.soc.value_or(-1) << " alarms=" << (d.soc ? d.alarms : -1)
	    << " charge=" << d.charge.value_or(-1) << " mv=" << d.millivolts
	    << " gps=" << bool(d.fix) << " faults=" << dem.active() << " trip=" << vehicle.trip
	    << " meters=" << vehicle.distance_units / 360000 << " moving=" << d.moving;
	if (d.fix && (event == Event::position || event == Event::sos)) {
		msg << " lat=" << d.fix->lat_e7 << " lon=" << d.fix->lon_e7;
	}
	if (!memory.push(msg.str())) {
		report(Fault::full, true);
	}
}

void Runtime::can(bsw::Frame frame)
{
	const auto result = router.receive(frame, power.routing());
	gateway.observe(result, *this);
	if (result.sample) {
		vehicle.receive(*result.sample, now, *this);
	}
}

void Runtime::ignition(bool active)
{
	if (power.ignition(active, now)) {
		if (active) {
			vehicle.start_trip(now);
			next_report = now + 10000;
		}
		publish(Event::power);
	}
}

void Runtime::location(Position fix)
{
	vehicle.locate(fix, now, *this);
}

void Runtime::fence(Fence bounds)
{
	vehicle.configure(bounds);
}

void Runtime::acceleration(Acceleration sample)
{
	vehicle.motion(sample, *this);
}

void Runtime::supply(int mv)
{
	vehicle.supply(mv, *this);
}

void Runtime::sos(bool active)
{
	if (active) {
		power.wake(now);
		emergency.trigger(*this);
		output.emplace_back("SOS_LOCAL");
	} else {
		emergency.pending = false;
	}
}

bool Runtime::link(bool up)
{
	if (up && power.mode == Mode::sleep) {
		return false;
	}
	cloud.link(up, now);
	return true;
}

bool Runtime::login()
{
	return cloud.authenticated(now);
}

bool Runtime::ack(std::uint64_t seq)
{
	if (memory.pending.empty() || memory.pending.front().seq != seq || !cloud.acknowledge(seq, *this)) {
		return false;
	}
	memory.pop();
	return true;
}

bool Runtime::ota(UpdateRequest request)
{
	if (request == UpdateRequest::ready) {
		if (upgrade.state != Update::downloading) {
			return false;
		}
		if (!verify_image || !verify_image()) {
			upgrade.request(UpdateRequest::cancel, now, conditions());
			power.wake(now);
			output.emplace_back("OTA VERIFY_FAILED");
			return false;
		}
	}
	if (!upgrade.request(request, now, conditions())) {
		return false;
	}
	power.wake(now);
	return true;
}

void Runtime::deny_control()
{
	++denied;
	output.emplace_back("DENIED");
}
}
