#pragma once
#include "BSW/Communication/sd.hpp"
#include "Platform/Linux/os/fd.hpp"
#include "Config/network.hpp"

namespace cp::host {
std::uint32_t bind_endpoint(int fd, std::uint16_t port, const EthernetConfig &config, bool discovery);

class DiscoverySocket {
	Fd socket_fd;
	bsw::Discovery service;
	std::uint32_t address;
	std::uint16_t port;
	void receive(int ready, bool awake, Millis now);
public:
	std::uint64_t offers = 0, drops = 0, heartbeats = 0;
	DiscoverySocket(const EthernetConfig &config, int poller);
	void cycle(int ready, bool awake, Millis now);
	bool subscribed() const { return service.active(); }
};
}
