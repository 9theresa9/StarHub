#pragma once
#include "BSW/Communication/types.hpp"
#include <functional>

namespace cp::bsw {
struct PduR {
	bool online = true;
	std::function<bool(const Frame &)> transmit;
	RouteResult receive(Frame frame, const RoutingPolicy &policy) const;
};
}
