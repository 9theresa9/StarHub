#include "RTE/runtime.hpp"
#include "BSW/Communication/com.hpp"
#include <stdexcept>
#include <utility>

namespace cp {
Runtime::Runtime(bsw::NvM &state, std::function<bool()> verifier)
	: verify_image(std::move(verifier)), memory(state)
{
	if (!bsw::valid(bsw::profile())) {
		throw std::runtime_error("invalid vehicle profile");
	}
	dem.restore(memory.diagnostics);
}

Conditions Runtime::conditions() const
{
	return {power.mode, emergency.pending, !power.protected_supply && !(dem.active() & static_cast<unsigned>(Fault::supply)),
		telematics.session == Session::online};
}

void Runtime::report(Fault fault, bool active)
{
	if (active != ((dem.active() & static_cast<unsigned>(fault)) != 0)) {
		journal.append(now, fault, active);
		if (fault_sink) {
			fault_sink(now, fault, active);
		}
	}
	const auto &data = vehicle.data;
	if (dem.set(fault, active, {now, static_cast<unsigned>(power.mode), data.millivolts,
				     data.speed.value_or(-1), data.soc.value_or(-1)})) {
		save_diagnostics();
	}
}

void Runtime::save_diagnostics()
{
	memory.diagnostics = dem.encode();
	memory.changed = true;
}

void Runtime::set_transmitter(std::function<bool(const bsw::Frame &)> transmit)
{
	router.transmit = std::move(transmit);
}

bool Runtime::route_group(std::string_view name, bool enabled)
{
	return power.request_group(name, enabled);
}

void Runtime::set_tx_online(bool online)
{
	router.online = online;
}

/** @brief 时间只能前进。处理到期事项后才接受同一时刻的外部输入。 */
void Runtime::advance(Millis time)
{
	if (time < now || time > UINT64_MAX - 60000) {
		throw std::runtime_error("invalid scheduler time");
	}
	now = time;
	dispatch();
}

std::optional<SessionRequest> Runtime::take_request()
{
	return std::exchange(request_out, std::nullopt);
}

void Runtime::dispatch()
{
	if (bus_a.advance(now)) {
		report(Fault::bus_a, false);
	}
	if (bus_b.advance(now)) {
		report(Fault::bus_b, false);
	}
	vehicle.run(now, power.mode, *this);
	if (upgrade.run(now, conditions())) {
		power.wake(now);
	}
	if (power.run(now, emergency.pending || upgrade.state != Update::idle, telematics.outstanding.has_value())) {
		vehicle.invalidate();
		if (router.database) {
			router.database->invalidate();
		}
		request_out.reset();
		telematics.link(false, now);
	}
	if (peripheral.enabled) {
		peripheral.run(now, awake());
	}
	if (network.enabled) {
		network.run(now, awake());
		if (requires_network && !network.connected) {
			telematics.link(false, now);
			request_out.reset();
		} else if (requires_network && !transport_enabled) {
			telematics.link(true, now);
		}
	}
	if (power.mode == Mode::driving && now >= next_report) {
		publish(Event::periodic);
		next_report = now + memory.report_ms;
	}
	commands.run(now, conditions(), vehicle.data);
	std::optional<std::uint64_t> seq;
	if (!memory.pending.empty()) {
		seq = memory.pending.front().seq;
	}
	auto tx = telematics.run(now, seq, *this);
	if (transport_enabled) {
		if (tx.login) {
			request_out = SessionRequest{MessageKind::login};
		} else if (tx.upload) {
			request_out = SessionRequest{MessageKind::upload, seq.value(), tx.retry, memory.pending.front().text};
		} else if (tx.heartbeat && !request_out) {
			request_out = SessionRequest{MessageKind::heartbeat};
		}
		return;
	}
	if (tx.login) {
		output.emplace_back("LOGIN");
	}
	if (tx.heartbeat) {
		output.emplace_back("HEARTBEAT");
	}
	if (tx.upload) {
		output.push_back("UPLOAD seq=" + std::to_string(seq.value()) +
			" retry=" + std::to_string(tx.retry) + " " + memory.pending.front().text);
	}
}
}
