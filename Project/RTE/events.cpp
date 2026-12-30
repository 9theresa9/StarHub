#include "RTE/runtime.hpp"
#include <sstream>

namespace cp {
void Runtime::publish(Event event)
{
	if (record_trigger && (event == Event::impact || event == Event::sos)) {
		record_trigger(event == Event::impact ? Trigger::impact : Trigger::sos, now);
	}
	static constexpr std::array labels{"VEHICLE","BATTERY","ALARM","POSITION","ENTER","EXIT",
					   "IMPACT","MOTION","PERIODIC","POWER","SOS","CHARGING","SUPPLY",
					   "TRIP_END","OVERSPEED","ALARM_CLEAR"};
	const auto &d = vehicle.data;
	std::ostringstream msg;
	msg << labels.at(static_cast<unsigned>(event)) << " ms=" << now
	    << " power=" << static_cast<int>(power.mode) << " speed=" << d.speed.value_or(-1)
	    << " soc=" << d.soc.value_or(-1) << " alarms=" << (d.soc ? d.alarms : -1)
	    << " charge=" << d.charge.value_or(-1) << " mv=" << d.millivolts
	    << " gps=" << bool(d.fix) << " faults=" << dem.active() << " trip=" << vehicle.trip
	    << " meters=" << vehicle.distance_units / 360000 << " moving=" << d.moving;
	if (event == Event::trip_end) {
		msg << " duration_ms=" << vehicle.elapsed << " drive_ms=" << vehicle.driving_ms
		    << " idle_ms=" << vehicle.idle_ms << " max_speed=" << vehicle.max_speed
		    << " overspeeds=" << vehicle.overspeeds;
	}
	if (d.fix && (event == Event::position || event == Event::sos)) {
		msg << " lat=" << d.fix->lat_e7 << " lon=" << d.fix->lon_e7;
	}
	if (!memory.push(msg.str())) {
		report(Fault::full, true);
	}
}

bsw::RoutingPolicy Runtime::routing() const
{
	auto policy = power.routing();
	if (!bus_a.online() || !bus_b.online()) {
		policy.enabled.fill(false);
	}
	return policy;
}

void Runtime::bus_event(char bus, bsw::BusEvent event)
{
	if (bus == 'A') {
		bus_a.signal(event, now);
		if (!bus_a.online()) {
			bus_dcm = {};
		}
		report(Fault::bus_a, !bus_a.online());
	} else if (bus == 'B') {
		bus_b.signal(event, now);
		report(Fault::bus_b, !bus_b.online());
	}
}

bool Runtime::checkpoint(Millis gap)
{
	watchdog.complete(gap);
	report(Fault::deadline, watchdog.overdue);
	return !watchdog.overdue;
}

void Runtime::can(bsw::Frame frame)
{
	auto policy = routing();
	policy.awake = policy.awake && bus_a.online();
	const auto result = router.receive(frame, policy, now);
	gateway.observe(result, *this);
	for (const auto &sample : result.samples) {
		if (sample) {
			vehicle.receive(*sample, now, *this);
		}
	}
}

void Runtime::ignition(bool active)
{
	if (power.ignition(active, now)) {
		if (active) {
			vehicle.start_trip(now);
			next_report = now + memory.report_ms;
		}
		publish(active ? Event::power : Event::trip_end);
	}
}

bool Runtime::accessory(bool active)
{
	const bool changed = power.accessory != active;
	if (!power.acc(active, now)) {
		return false;
	}
	if (changed) {
		publish(Event::power);
	}
	return true;
}

bool Runtime::wake(std::string_view source)
{
	if (power.protected_supply || (source != "CAN" && source != "CELL")) {
		return false;
	}
	power.wake(now, source == "CAN" ? "CAN" : "CELL");
	return true;
}

bool Runtime::wake_timer(Millis delay)
{
	if (delay > 60000) {
		return false;
	}
	power.timer = delay ? now + delay : 0;
	return true;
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
	power.supply(mv, now);
	vehicle.supply(mv, *this);
}

void Runtime::sos(bool active)
{
	if (active) {
		power.wake(now, "SOS");
		emergency.trigger(*this);
		output.emplace_back("SOS_LOCAL");
	} else {
		emergency.pending = false;
	}
}

void Runtime::enable_modem(bool simulated)
{
	network.enabled = true;
	network.simulated = simulated;
}

bool Runtime::simulate_peripheral(PeripheralSample sample)
{
	if (!peripheral.simulated || !awake()) {
		return false;
	}
	peripheral_sample(sample);
	return true;
}

bool Runtime::simulate_radio(std::string_view action, int signal)
{
	if (!network.simulated || !awake()) {
		return false;
	}
	auto state = network.radio;
	if (signal >= 0) {
		if (signal > 100 || (action != "LTE" && action != "NR")) {
			return false;
		}
		state.access = action == "LTE" ? Access::lte : Access::nr;
		state.signal = signal;
	} else if (action == "UP" && network.dial_requested()) {
		state.bearer = true;
	} else if (action == "DOWN" && network.connected) {
		state.bearer = false;
	} else if (action == "FAIL" && network.dial_requested()) {
		state.failed = true;
	} else if (action == "NO_SIM" || action == "LOCKED" || action == "SEARCH") {
		state = {action == "NO_SIM" ? Access::absent : action == "LOCKED" ? Access::locked : Access::searching};
	} else {
		return false;
	}
	radio(state);
	return true;
}

bool Runtime::link(bool up)
{
	if (up && !transport_ready()) {
		return false;
	}
	telematics.link(up, now);
	return true;
}

bool Runtime::login()
{
	return telematics.authenticated(now);
}

bool Runtime::ack(std::uint64_t seq)
{
	if (memory.pending.empty() || memory.pending.front().seq != seq || !telematics.acknowledge(seq, *this)) {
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
