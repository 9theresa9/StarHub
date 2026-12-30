#include "Platform/Linux/can/socketcan.hpp"
#include "Platform/Linux/os/fd.hpp"
#include "Platform/Linux/can/cantp.hpp"
#include <cerrno>
#include <cstring>
#include <linux/can.h>
#include <linux/can/error.h>
#include <linux/can/raw.h>
#include <net/if.h>
#include <stdexcept>
#include <string>
#include <sys/socket.h>
#include <unistd.h>

namespace cp::host {
/** @brief 仅允许 Linux 虚拟 CAN 设备，发送侧不订阅回环流量。 */
void bind_can(int fd, const char *name, bool tx)
{
	std::string path = std::string("/sys/devices/virtual/net/") + name;
	auto index = if_nametoindex(name);
	if (index == 0 || index > INT32_MAX || access(path.c_str(), F_OK)) {
		throw std::runtime_error("vcan unavailable");
	}
	const can_err_mask_t errors = CAN_ERR_BUSOFF | CAN_ERR_RESTARTED;
	check(setsockopt(fd, SOL_CAN_RAW, CAN_RAW_ERR_FILTER, &errors, sizeof(errors)));
	if (tx) {
		check(setsockopt(fd, SOL_CAN_RAW, CAN_RAW_FILTER, nullptr, 0));
	}
	sockaddr_can addr{};
	addr.can_family = AF_CAN;
	addr.can_ifindex = static_cast<int>(index);
	check(bind(fd, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)));
}

std::optional<CanInput> read_can(int fd, bool isotp)
{
	can_frame raw{};
	auto received = read(fd, &raw, sizeof(raw));
	if (received < 0 && (errno == EINTR || errno == EAGAIN)) {
		return {};
	}
	if (received != sizeof(raw) || raw.len > CAN_MAX_DLEN) {
		throw std::runtime_error("invalid CAN datagram");
	}
	if (raw.can_id & CAN_ERR_FLAG) {
		return (raw.can_id & CAN_ERR_BUSOFF) ? bsw::BusEvent::off : bsw::BusEvent::restarted;
	}
	// 先处理错误帧，再隔离诊断流量，避免合并过滤器丢掉 Bus-Off 通知。
	if (isotp && (raw.can_id == tp_request || raw.can_id == tp_response)) {
		return {};
	}
	bsw::Frame frame;
	frame.unsupported = (raw.can_id & ~CAN_SFF_MASK) != 0;
	frame.id = raw.can_id & CAN_SFF_MASK;
	frame.length = raw.len;
	std::memcpy(frame.data.data(), raw.data, raw.len);
	return frame;
}

bool write_can(int fd, const bsw::Frame &frame)
{
	if (frame.length > CAN_MAX_DLEN || frame.id > CAN_SFF_MASK) {
		return false;
	}
	can_frame raw{};
	raw.can_id = frame.id;
	raw.len = static_cast<std::uint8_t>(frame.length);
	std::memcpy(raw.data, frame.data.data(), frame.length);
	return write(fd, &raw, sizeof(raw)) == sizeof(raw);
}
}
