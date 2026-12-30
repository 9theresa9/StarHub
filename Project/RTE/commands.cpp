#include "RTE/runtime.hpp"
#include <sstream>

namespace cp {
std::optional<SessionRequest> Runtime::command_poll() const
{
	if (commands.policy == CommandPolicy::disabled || telematics.session != Session::online ||
	    telematics.outstanding || !transport_ready()) {
		return {};
	}
	return SessionRequest{MessageKind::poll, memory.command_id, 0, memory.command_result};
}

/** @brief 通信线程已验证请求标识和下一序号。仅事件循环依据当前车辆状态授权并执行。 */
bool Runtime::accept_command(std::uint64_t previous, std::string_view text)
{
	if (previous != memory.command_id || previous == UINT64_MAX || !transport_ready() ||
	    commands.policy == CommandPolicy::disabled || telematics.session != Session::online) {
		return false;
	}
	const auto &data = vehicle.data;
	const auto command = commands.authorize(text, conditions(), data);
	using asw::Operation;
	std::ostringstream reply;
	switch (command.operation) {
		case Operation::vehicle:
			reply << "OK VEHICLE mode=" << int(power.mode) << " speed=" << data.speed.value_or(-1)
			      << " soc=" << data.soc.value_or(-1) << " charge=" << data.charge.value_or(-1)
			      << " mv=" << data.millivolts << " moving=" << data.moving << " sos=" << emergency.pending;
			break;
		case Operation::faults:
			reply << "OK DTC active=" << dem.active() << " history=" << dem.history();
			break;
		case Operation::trip:
			reply << "OK TRIP id=" << vehicle.trip << " ms=" << vehicle.elapsed
			      << " meters=" << vehicle.distance_units / 360000;
			break;
		case Operation::report:
			memory.report_ms = command.value;
			[[fallthrough]];
		case Operation::config:
			reply << "OK CONFIG report_ms=" << memory.report_ms;
			break;
		case Operation::update:
			reply << "OK OTA state=" << int(upgrade.state) << " commits=" << upgrade.commits
			      << " aborts=" << upgrade.aborts;
			break;
		case Operation::begin:
		case Operation::ready:
		case Operation::cancel: {
			const auto action = command.operation == Operation::begin ? UpdateRequest::begin :
				command.operation == Operation::ready ? UpdateRequest::ready : UpdateRequest::cancel;
			reply << (ota(action) ? "OK" : "FAILED") << " OTA state=" << int(upgrade.state);
			break;
		}
		case Operation::find:
			commands.find(now);
			reply << "OK VIRTUAL_FIND duration_ms=5000";
			break;
		case Operation::invalid:
			reply << "INVALID";
			break;
		case Operation::denied:
			++commands.denied;
			reply << "DENIED";
			break;
	}
	memory.command_result = reply.str();
	++memory.command_id;
	memory.changed = true;
	return true;
}
}
