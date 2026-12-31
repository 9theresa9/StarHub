#include "Platform/Linux/ethernet/network.hpp"
#include <array>
#include <cerrno>
#include <cstring>
#include <linux/if_vlan.h>
#include <linux/sockios.h>
#include <net/if.h>
#include <netinet/in.h>
#include <stdexcept>
#include <sys/ioctl.h>
#include <sys/socket.h>

namespace cp::host {
/** @brief 核对现有 VLAN 子接口的 VID 与地址，禁止自动回退。
 * @param[in] fd 待绑定描述符
 * @param[in] config 网络配置
 * @return 已验证的私有 IPv4 地址
 */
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

/** @brief 按配置绑定回环或指定 VLAN，按需加入发现组。
 * @param[in] fd 已创建的 IPv4 套接字
 * @param[in] port 本地服务端口
 * @param[in] config 接口与 VID
 * @param[in] discovery 是否为服务发现端点
 * @return 主机字节序的服务地址
 */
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

/** @brief 绑定 SD 接口，保持发现地址与快照服务一致。
 * @param[in] config 服务和发现参数
 * @param[in] poller 平台事件集合
 */
DiscoverySocket::DiscoverySocket(const EthernetConfig &config, int poller)
	: socket_fd(socket(AF_INET, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0)),
	  service(config.service_id, config.event_group, config.event_id, config.max_ttl, config.heartbeat_ms),
	  address(bind_endpoint(socket_fd.get(), config.sd, config, true)), port(config.someip)
{
	watch(poller, socket_fd.get());
}

/** @brief 单次非阻塞投递，无排队与重试。
 * @param[in] fd 发现套接字
 * @param[in] destination 接收端
 * @param[in] data 完整数据报
 * @return 内核完整接收时为真
 */
static bool send_sd(int fd, const sockaddr_in &destination, bsw::View data)
{
	return sendto(fd, data.data(), data.size(), MSG_NOSIGNAL,
		reinterpret_cast<const sockaddr *>(&destination), sizeof(destination)) == static_cast<ssize_t>(data.size());
}

/** @brief 每轮最多处理一个请求，确认发送失败时不激活新的订阅。
 * @param[in] ready 就绪描述符
 * @param[in] awake 电源许可
 * @param[in] now 单调毫秒
 */
void DiscoverySocket::receive(int ready, bool awake, Millis now)
{
	std::array<std::uint8_t, 56> frame{}, reply{};
	bsw::Writer out(reply);
	sockaddr_in sender{};
	socklen_t size = sizeof(sender);
	const auto n = recvfrom(ready, frame.data(), frame.size(), MSG_TRUNC,
		reinterpret_cast<sockaddr *>(&sender), &size);
	if (n < 0 && (errno == EAGAIN || errno == EINTR)) {
		return;
	}
	if (!awake || size != sizeof(sender) || sender.sin_family != AF_INET || !sender.sin_port) {
		++drops;
		return;
	}
	auto candidate = service;
	if (n == 44 && candidate.offer(bsw::View(frame).first(44), out, address, port)) {
		if (!send_sd(ready, sender, out.data())) {
			++drops;
			return;
		}
		++offers;
	} else if (n != 56 || address != INADDR_LOOPBACK || ntohl(sender.sin_addr.s_addr) != INADDR_LOOPBACK ||
		   !candidate.subscribe(frame, out, ntohs(sender.sin_port), now) ||
		   (!out.data().empty() && !send_sd(ready, sender, out.data()))) {
		++drops;
		return;
	}
	service = candidate;
}

/** @brief 先处理退订再检查心跳，空闲时由定时器推动到期。
 * @param[in] ready 事件描述符
 * @param[in] awake 电源许可
 * @param[in] now 单调毫秒
 */
void DiscoverySocket::cycle(int ready, bool awake, Millis now)
{
	service.advance(now, awake);
	if (ready == socket_fd.get()) {
		receive(ready, awake, now);
	}
	if (!service.active()) {
		return;
	}
	std::array<std::uint8_t, 16> event{};
	bsw::Writer out(event);
	if (const auto target = service.heartbeat(out, now)) {
		sockaddr_in destination{};
		destination.sin_family = AF_INET;
		destination.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
		destination.sin_port = htons(target);
		if (send_sd(socket_fd.get(), destination, out.data())) {
			++heartbeats;
		} else {
			++drops;
		}
	}
}
}
