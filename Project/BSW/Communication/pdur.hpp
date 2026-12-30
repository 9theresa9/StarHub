#pragma once
#include "BSW/Communication/types.hpp"
#include <functional>
#include "BSW/Communication/database.hpp"

namespace cp::bsw {
struct PduR {
	std::optional<Database> database;
	bool online = true;
	std::function<bool(const Frame &)> transmit;
	RouteResult receive(Frame frame, const RoutingPolicy &policy, Millis now);
};
}
