#include "Platform/Linux/ethernet/network.hpp"
#include <array>
#include <cstring>
#include <linux/if_vlan.h>
#include <linux/sockios.h>
#include <net/if.h>
#include <netinet/in.h>
#include <stdexcept>
#include <sys/ioctl.h>
#include <sys/socket.h>

namespace cp::host {
/** @brief 只使用已配置的 Linux VLAN 子接口。校验实际 VID 和私网地址，禁止回退到其他网卡。 */
static in_addr vlan_address(int fd, const EthernetConfig &config)
{
	const auto &name = config.interface;
	if (name.empty() || name.size() >= IFNAMSIZ) {
		throw std::invalid_argument("invalid VLAN interface");
	}
	vlan_ioctl_args vlan{};
	vlan.cmd = GET_VLAN_VID_CMD;
	std::memcpy(vlan.device1, name.c_str(), name.size() + 1);
	check(ioctl(fd, SIOCGIFVLAN, &vlan));
	if (vlan.u.VID != config.vlan) {
		throw std::invalid_argument("VLAN ID mismatch");
	}
	check(setsockopt(fd, SOL_SOCKET, SO_BINDTODEVICE, name.c_str(), static_cast<socklen_t>(name.size() + 1)));
	ifreq request{};
	std::memcpy(request.ifr_name, name.c_str(), name.size() + 1);
	check(ioctl(fd, SIOCGIFADDR, &request));
	sockaddr_in local{};
	std::memcpy(&local, &request.ifr_addr, sizeof(local));
	const auto ip = ntohl(local.sin_addr.s_addr);
	if ((ip >> 24U) != 10 && (ip >> 20U) != 0xac1 && (ip >> 16U) != 0xc0a8) {
		throw std::invalid_argument("VLAN needs a private IPv4 address");
	}
	return local.sin_addr;
}

std::uint32_t bind_endpoint(int fd, std::uint16_t port, const EthernetConfig &config, bool discovery)
{
	const in_addr ip = config.vlan ? vlan_address(fd, config) : in_addr{htonl(INADDR_LOOPBACK)};
	sockaddr_in local{};
	local.sin_family = AF_INET;
	local.sin_port = htons(port);
	local.sin_addr = ip;
	if (discovery && config.vlan) {
		const int disabled = 0;
		check(setsockopt(fd, IPPROTO_IP, IP_MULTICAST_ALL, &disabled, sizeof(disabled)));
		const ip_mreq group{{htonl(0xefc00001U)}, ip};
		check(setsockopt(fd, IPPROTO_IP, IP_ADD_MEMBERSHIP, &group, sizeof(group)));
		local.sin_addr.s_addr = htonl(INADDR_ANY);
	}
	check(bind(fd, reinterpret_cast<const sockaddr *>(&local), sizeof(local)));
	return ntohl(ip.s_addr);
}

DiscoverySocket::DiscoverySocket(const EthernetConfig &config, int poller)
	: socket_fd(socket(AF_INET, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0)),
	  address(bind_endpoint(socket_fd.get(), config.sd, config, true)), port(config.someip)
{
	watch(poller, socket_fd.get());
}

void DiscoverySocket::receive(int ready, bool awake)
{
	if (ready != socket_fd.get()) {
		return;
	}
	std::array<std::uint8_t, 44> frame{};
	std::array<std::uint8_t, 56> reply{};
	bsw::Writer out(reply);
	sockaddr_in sender{};
	socklen_t size = sizeof(sender);
	const auto n = recvfrom(ready, frame.data(), frame.size(), MSG_TRUNC,
		reinterpret_cast<sockaddr *>(&sender), &size);
	if (n != static_cast<ssize_t>(frame.size()) || !awake || !sender.sin_port ||
	    !service.offer(frame, out, address, port) ||
	    sendto(ready, reply.data(), reply.size(), MSG_NOSIGNAL,
		reinterpret_cast<const sockaddr *>(&sender), size) != static_cast<ssize_t>(reply.size())) {
		++drops;
	} else {
		++offers;
	}
}
}
