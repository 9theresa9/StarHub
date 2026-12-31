#include "Platform/Linux/can/socketcan.hpp"
#include "Platform/Linux/os/fd.hpp"
#include "BSW/Communication/tunnel.hpp"
#include <cerrno>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

namespace cp::host {
namespace {
/** @brief 绑定固定回环地址并限定唯一对端。
 * @param[in] fd 非阻塞 UDP 描述符
 * @param[in] channel 本地与对端端口
 */
static void bind_udp(int fd, const bsw::Channel &channel)
{
	sockaddr_in endpoint{};
	endpoint.sin_family = AF_INET;
	endpoint.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	endpoint.sin_port = htons(static_cast<std::uint16_t>(channel.local));
	check(bind(fd, reinterpret_cast<sockaddr *>(&endpoint), sizeof(endpoint)));
	endpoint.sin_port = htons(static_cast<std::uint16_t>(channel.peer));
	check(connect(fd, reinterpret_cast<sockaddr *>(&endpoint), sizeof(endpoint)));
}

class UdpPort final : public FramePort {
	Fd handle;
	bsw::Tunnel codec;
	bsw::Medium medium;
	PortCounters stats{};
public:
	explicit UdpPort(const PortBinding &binding);
	int descriptor() const override { return handle.get(); }
	PortCapabilities capabilities() const override { return {true, true}; }
	PortRead receive() override;
	PortResult send(const bsw::Frame &frame) override;
	PortCounters counters() const override { return stats; }
};

/** @brief 隔离各端口的会话号和编解码参数。
 * @param[in] binding 已校验的端口配置
 */
UdpPort::UdpPort(const PortBinding &binding)
	: handle(socket(AF_INET, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0)),
	  codec(binding.config.notification), medium(binding.config.medium)
{
	bind_udp(handle.get(), binding.config);
}

/** @brief 解码一份回环数据报，超长和非法格式单独计数。
 * @return 合法载荷或接收结果码
 */
PortRead UdpPort::receive()
{
	bsw::Datagram packet;
	const auto size = recv(handle.get(), packet.data.data(), packet.data.size(), MSG_TRUNC);
	if (size > 0 && static_cast<std::size_t>(size) <= packet.data.size()) {
		auto bytes = std::span(packet.data).first(static_cast<std::size_t>(size));
		if (auto frame = codec.decode(0, medium, bytes)) {
			return *frame;
		}
	}
	if (size < 0) {
		return errno == EAGAIN || errno == EINTR ? PortResult::empty : port_error(errno);
	}
	++stats.invalid;
	return PortResult::invalid;
}

/** @brief 编码并投递单个非阻塞数据报。
 * @param[in] frame 已授权的帧
 * @return 提交结果或编码错误
 */
PortResult UdpPort::send(const bsw::Frame &frame)
{
	const auto packet = codec.encode(frame, medium);
	if (!packet.size) {
		return PortResult::invalid;
	}
	const auto written = write(handle.get(), packet.data.data(), packet.size);
	if (written < 0) {
		return port_error(errno);
	}
	return written == static_cast<ssize_t>(packet.size) ? PortResult::ok : PortResult::io;
}
}

/** @brief 构造回环网络端口。
 * @param[in] binding 接线参数
 * @return 由端口表独占的实例
 */
std::unique_ptr<FramePort> open_udp(const PortBinding &binding)
{
	return std::make_unique<UdpPort>(binding);
}
}
