#pragma once
#include "RTE/ports.hpp"
#include <string_view>

namespace cp::asw {
enum class Operation {
	vehicle, faults, trip, config, report, update, begin, ready, cancel, find, invalid, denied
};

struct Command {
	Operation operation;
	unsigned value = 0;
};

/** @brief 应用命令白名单。与链路协议及本地调试命令隔离。 */
class CommandService {
	Millis find_until = 0;
public:
	CommandPolicy policy = CommandPolicy::disabled;
	std::uint64_t denied = 0;
	std::string_view name() const;
	Command authorize(std::string_view text, Conditions state, const VehicleData &vehicle) const;
	void find(Millis now) { find_until = now + 5000; }
	bool finding() const { return find_until != 0; }
	void run(Millis now, Conditions state, const VehicleData &vehicle);
};
}
