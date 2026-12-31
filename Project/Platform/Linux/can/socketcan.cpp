#include "Platform/Linux/can/socketcan.hpp"
#include "Platform/Linux/os/fd.hpp"
#include <cerrno>
#include <cstring>
#include <linux/can.h>
#include <linux/can/error.h>
#include <linux/can/raw.h>
#include <net/if.h>
#include <stdexcept>
#include <string>
#include <sys/socket.h>
#include <sys/ioctl.h>
#include <unistd.h>

namespace cp::host {
/** @brief 物理设备仅允许接收，禁止本套接字接收自身发送的帧。
 * @param[in] fd RAW 套接字
 * @param[in] name 接口名
 * @param[in] channel 接收模式与帧格式
 * @param[in] tx 为真时只订阅错误事件
 * @return 已通过设备校验的接口编号
 * @throws std::runtime_error 设备不存在或绑定失败
 */
static int bind_can(int fd, const char *name, const bsw::Channel &channel, bool tx)
{
	std::string path = std::string("/sys/devices/virtual/net/") + name;
	auto index = if_nametoindex(name);
	if (index == 0 || index > INT32_MAX || (!channel.listen && access(path.c_str(), F_OK))) {
		throw std::runtime_error("vcan unavailable");
	}
	ifreq request{};
	request.ifr_ifindex = static_cast<int>(index);
	check(ioctl(fd, SIOCGIFNAME, &request));
	if (std::strcmp(request.ifr_name, name) != 0) {
		throw std::runtime_error("CAN interface changed");
	}
	check(ioctl(fd, SIOCGIFFLAGS, &request));
	if (!(request.ifr_flags & IFF_UP)) {
		throw std::runtime_error("CAN interface down");
	}
	const int yes = 1, no = 0;
	if (channel.fd) {
		check(setsockopt(fd, SOL_CAN_RAW, CAN_RAW_FD_FRAMES, &yes, sizeof(yes)));
	}
	check(setsockopt(fd, SOL_SOCKET, SO_RXQ_OVFL, &yes, sizeof(yes)));
	check(setsockopt(fd, SOL_CAN_RAW, CAN_RAW_RECV_OWN_MSGS, &no, sizeof(no)));
	const can_err_mask_t errors = CAN_ERR_BUSOFF | CAN_ERR_RESTARTED;
	check(setsockopt(fd, SOL_CAN_RAW, CAN_RAW_ERR_FILTER, &errors, sizeof(errors)));
	if (tx) {
		check(setsockopt(fd, SOL_CAN_RAW, CAN_RAW_FILTER, nullptr, 0));
	}
	sockaddr_can addr{};
	addr.can_family = AF_CAN;
	addr.can_ifindex = static_cast<int>(index);
	check(bind(fd, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)));
	return addr.can_ifindex;
}

namespace {
class SocketCan final : public FramePort {
	Fd handle;
	int index = 0;
	const unsigned arbitration, data_rate;
	const bool passive, fd_enabled;
	std::uint32_t overflow = 0;
	PortCounters stats{};
	void account(const bsw::Frame &frame);
public:
	explicit SocketCan(const PortBinding &binding);
	int descriptor() const override { return handle.get(); }
	PortCapabilities capabilities() const override { return {!passive, fd_enabled, index}; }
	PortRead receive() override;
	PortResult send(const bsw::Frame &frame) override;
	PortCounters counters() const override { return stats; }
};

/** @brief 在启动时配置 SocketCAN 过滤器及负载估算参数。
 * @param[in] binding 单通道装配信息
 */
SocketCan::SocketCan(const PortBinding &binding)
	: handle(socket(AF_CAN, SOCK_RAW | SOCK_NONBLOCK | SOCK_CLOEXEC, CAN_RAW)),
	  arbitration(binding.config.arbitration), data_rate(binding.config.data_rate),
	  passive(binding.config.listen), fd_enabled(binding.config.fd)
{
	index = bind_can(handle.get(), binding.device.c_str(), binding.config, !binding.ingress);
	stats.busy_ns = 0;
}

/** @brief 每次只接收一个内核帧，溢出计数按无符号差处理回卷。
 * @return 原始帧、控制器事件或接收结果码
 */
PortRead SocketCan::receive()
{
	const int fd = handle.get();
	canfd_frame raw{};
	iovec payload{&raw, sizeof(raw)};
	alignas(cmsghdr) unsigned char control[CMSG_SPACE(sizeof(std::uint32_t))]{};
	msghdr message{};
	message.msg_iov = &payload;
	message.msg_iovlen = 1;
	message.msg_control = control;
	message.msg_controllen = sizeof(control);
	const auto received = recvmsg(fd, &message, MSG_TRUNC);
	if (received < 0) {
		return errno == EAGAIN || errno == EINTR ? PortResult::empty : port_error(errno);
	}
	const bool extended = received == CANFD_MTU;
	if ((!extended && received != CAN_MTU) || raw.len > (extended ? CANFD_MAX_DLEN : CAN_MAX_DLEN)) {
		return PortResult::invalid;
	}
	for (auto *item = CMSG_FIRSTHDR(&message); item; item = CMSG_NXTHDR(&message, item)) {
		if (item->cmsg_level == SOL_SOCKET && item->cmsg_type == SO_RXQ_OVFL &&
		    item->cmsg_len >= CMSG_LEN(sizeof(std::uint32_t))) {
			std::uint32_t total = 0;
			std::memcpy(&total, CMSG_DATA(item), sizeof(total));
			stats.dropped += total - overflow;
			overflow = total;
		}
	}
	if (raw.can_id & CAN_ERR_FLAG) {
		return (raw.can_id & CAN_ERR_BUSOFF) ? bsw::BusEvent::off : bsw::BusEvent::restarted;
	}
	bsw::Frame frame;
	if (extended) {
		frame.format = raw.flags & CANFD_BRS ? bsw::Format::brs : bsw::Format::fd;
	}
	frame.unsupported = (raw.can_id & ~CAN_SFF_MASK) != 0;
	frame.id = raw.can_id & CAN_SFF_MASK;
	frame.length = raw.len;
	std::memcpy(frame.data.data(), raw.data, raw.len);
	account(frame);
	return frame;
}

/** @brief 按帧格式选择 Linux MTU，短写不重试。
 * @param[in] frame 已完成格式和出口检查的帧
 * @return 内核完整接受时返回成功，否则返回错误类别
 */
PortResult SocketCan::send(const bsw::Frame &frame)
{
	if (passive || frame.unsupported || frame.id > CAN_SFF_MASK ||
	    (!fd_enabled && frame.format != bsw::Format::classic) || !bsw::valid_length(frame.format, frame.length)) {
		return PortResult::invalid;
	}
	const int fd = handle.get();
	canfd_frame raw{};
	raw.flags = frame.format == bsw::Format::brs ? CANFD_BRS : 0;
	raw.can_id = frame.id;
	raw.len = static_cast<std::uint8_t>(frame.length);
	std::memcpy(raw.data, frame.data.data(), frame.length);
	const auto size = frame.format == bsw::Format::classic ? CAN_MTU : CANFD_MTU;
	const auto written = write(fd, &raw, size);
	if (written != static_cast<ssize_t>(size)) {
		return written < 0 ? port_error(errno) : PortResult::io;
	}
	account(frame);
	return PortResult::ok;
}

/** @brief 不计位填充、重发的占线时间估算。
 * @param[in] frame 控制器收到或接受发送的帧
 */
void SocketCan::account(const bsw::Frame &frame)
{
	const auto rate = frame.format == bsw::Format::brs ? data_rate : arbitration;
	const auto overhead = frame.format == bsw::Format::classic ? 47U : 67U;
	*stats.busy_ns += 1000000000ULL * overhead / arbitration + 8000000000ULL * frame.length / rate;
}
}

/** @brief 构造内核 CAN 端口。
 * @param[in] binding 接线参数
 * @return 由端口表独占的实例
 */
std::unique_ptr<FramePort> open_socketcan(const PortBinding &binding)
{
	return std::make_unique<SocketCan>(binding);
}
}
