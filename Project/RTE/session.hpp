#pragma once
#include "RTE/session_port.hpp"
#include "Application/platform_service/platform_service.hpp"
#include "BSW/Storage/nvm.hpp"
#include <vector>

namespace cp {
/** @brief BLE、HTTPS、MQTTS 和台架共用的登录、重试与确认路径。 */
class SessionManager {
	asw::Telematics telematics;
	bool transport_enabled = false, requires_network = true;
	std::optional<SessionRequest> request_out;
public:
	void enable(bool needs_network);
	bool enabled() const { return transport_enabled; }
	bool needs_link() const { return requires_network; }
	const asw::Telematics &state() const { return telematics; }
	void link(bool up, Millis now);
	bool login(Millis now) { return telematics.authenticated(now); }
	bool ack(std::uint64_t seq, bsw::NvM &memory, Outputs &out);
	bool current(const SessionRequest &request) const;
	std::optional<SessionRequest> take();
	void run(Millis now, const bsw::NvM &memory, Outputs &out, std::vector<std::string> &output);
};
}
