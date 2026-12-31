#pragma once
#include "Platform/Linux/can/frame_port.hpp"

namespace cp { class GatewayPath; }
namespace cp::host {
int replay_gateway(GatewayPath &gateway);
int serve_gateway(GatewayPath &gateway, FrameDrivers drivers = FrameDrivers{});
}
