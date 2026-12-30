#include "Application/command_service/command_service.hpp"
#include <charconv>
#include <utility>

namespace cp::asw {
std::string_view CommandService::name() const
{
	switch (policy) {
		case CommandPolicy::read:
			return "read";
		case CommandPolicy::manage:
			return "manage";
		case CommandPolicy::bench:
			return "bench";
		default:
			return "disabled";
	}
}

static bool parked(Conditions state, const VehicleData &vehicle)
{
	return state.connected && state.mode == Mode::parked && state.power_ok && !state.sos &&
		!vehicle.moving && !vehicle.impact && vehicle.speed.value_or(0) == 0;
}

Command CommandService::authorize(std::string_view text, Conditions state, const VehicleData &vehicle) const
{
	if (policy == CommandPolicy::disabled || !state.connected || state.mode == Mode::sleep) {
		return {Operation::denied};
	}
	static constexpr std::array queries{
		std::pair{"GET VEHICLE", Operation::vehicle}, std::pair{"GET DTC", Operation::faults},
		std::pair{"GET TRIP", Operation::trip}, std::pair{"GET CONFIG", Operation::config},
		std::pair{"GET OTA", Operation::update}
	};
	for (const auto &[name_text, operation] : queries) {
		if (text == name_text) {
			return {operation};
		}
	}
	if (policy == CommandPolicy::read) {
		return {Operation::denied};
	}
	if (text == "OTA CANCEL") {
		return {Operation::cancel};
	}
	if (!parked(state, vehicle)) {
		return {Operation::denied};
	}
	constexpr std::string_view prefix = "SET REPORT_MS ";
	if (text.starts_with(prefix)) {
		text.remove_prefix(prefix.size());
		unsigned value = 0;
		const auto end = text.data() + text.size();
		const auto parsed = std::from_chars(text.data(), end, value);
		if (parsed.ec != std::errc{} || parsed.ptr != end || value < 1000 || value > 60000) {
			return {Operation::invalid};
		}
		return {Operation::report, value};
	}
	// 管理模式的升级必须有有效的零车速观测。仅独立台架允许省略车速输入。
	if ((text == "OTA BEGIN" || text == "OTA READY") &&
	    policy != CommandPolicy::bench && !vehicle.speed.has_value()) {
		return {Operation::denied};
	}
	if (text == "OTA BEGIN") {
		return {Operation::begin};
	}
	if (text == "OTA READY") {
		return {Operation::ready};
	}
	if (text == "CONTROL FIND" && policy == CommandPolicy::bench) {
		return {Operation::find};
	}
	return {Operation::denied};
}

void CommandService::run(Millis now, Conditions state, const VehicleData &vehicle)
{
	if (find_until && (now >= find_until || !parked(state, vehicle))) {
		find_until = 0;
	}
}
}
