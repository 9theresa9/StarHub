#pragma once
#include "Platform/Linux/can/frame_port.hpp"
#include "Platform/Linux/os/fd.hpp"
#include <chrono>
#include "Platform/Linux/can/relay.hpp"

namespace cp { class Runtime; }
namespace cp::host {
/** @brief 产品 CAN 端点拥有 RAW 和可选 ISO-TP 描述符，最小入口仅复用 FramePorts。 */
class CanEndpoint {
	using Clock = std::chrono::steady_clock;
	Runtime &rt;
	int poller;
	bool local_enabled;
	Millis retry_tp = 0;
	void open_tp();
	FramePorts ports;
	std::optional<Fd> tp;
	std::array<std::optional<Relay>, bsw::diagnostic_limit> relays{};
	std::size_t relay_count = 0;
	Clock::time_point received{};
	std::int64_t peak = 0;
	std::uint64_t samples = 0;
public:
	CanEndpoint(int ep, Runtime &runtime, bool diagnostics, FrameDrivers drivers = FrameDrivers{});
	~CanEndpoint();
	void tick();
	std::optional<RunScope> handle(int fd, Clock::time_point boundary);
	unsigned paused_count() const { return ports.paused_count(); }
	std::string metrics() const;
};
}
