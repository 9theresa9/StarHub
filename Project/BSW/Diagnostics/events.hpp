#pragma once
#include "RTE/ports.hpp"

namespace cp::bsw {
struct EventConfig {
	Fault source;
	unsigned dtc;
};
using EventTable = std::array<EventConfig, 10 + bus_limit>;
const EventTable &diagnostic_events();
}
