#pragma once
#include "BSW/Communication/sd.hpp"
#include "Platform/Linux/os/fd.hpp"
#include "Platform/Linux/os/settings.hpp"

namespace cp::host {
std::uint32_t bind_endpoint(int fd, std::uint16_t port, const EthernetConfig &config, bool discovery);

class DiscoverySocket {
	Fd socket_fd;
	bsw::Discovery service;
	std::uint32_t address;
	std::uint16_t port;
public:
	std::uint64_t offers = 0, drops = 0;
	DiscoverySocket(const EthernetConfig &config, int poller);
	void receive(int ready, bool awake);
};
}
