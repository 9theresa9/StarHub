#pragma once
#include "BSW/Communication/routes.hpp"
#include "BSW/Diagnostics/relay.hpp"
#include "Platform/Linux/os/fd.hpp"
#include <optional>

namespace cp::host {
/** @brief 回环测试仪与同总线许可目标之间的非阻塞诊断端点。 */
class Relay {
	int ep;
	bsw::DiagnosticLink config;
	std::vector<bsw::DiagnosticLink> targets;
	int index;
	Fd listener;
	std::optional<Fd> client, transport;
	bsw::DiagnosticRelay protocol;
	std::array<std::uint8_t, 76> input{};
	std::array<std::uint8_t, 544> output{};
	std::size_t used = 0, size = 0, sent = 0;
	Millis since = 0;
	std::uint64_t timeouts = 0, rejected = 0;
	bool submit(bsw::View pdu);
	bool receive(Millis now, bool permitted);
	bool respond();
	bool flush();
	void close_session();
public:
	Relay(int poller, int device, const bsw::DiagnosticLink &link, std::span<const bsw::DiagnosticLink> links);
	void rebind(int device);
	char bus() const { return config.bus; }
	void tick(Millis now, bool permitted);
	bool handle(int fd, Millis now, bool permitted);
	std::uint64_t timeout_count() const { return timeouts; }
	std::uint64_t rejection_count() const { return rejected; }
	std::string metrics() const;
};
}
