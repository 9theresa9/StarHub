#pragma once
#include "Platform/Linux/can/frame_port.hpp"

namespace cp::host {
std::unique_ptr<FramePort> open_socketcan(const PortBinding &binding);
std::unique_ptr<FramePort> open_udp(const PortBinding &binding);
}
