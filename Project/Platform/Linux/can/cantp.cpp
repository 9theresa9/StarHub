#include "Platform/Linux/can/cantp.hpp"
#include "Platform/Linux/os/fd.hpp"
#include "RTE/runtime.hpp"
#include <array>
#include <charconv>
#include <linux/can.h>
#include <linux/can/isotp.h>
#include <net/if.h>
#include <stdexcept>
#include <sys/socket.h>

namespace cp::host {
/** @brief 仅在原始套接字已经验证为虚拟总线的 vcan0 上绑定台架物理寻址。 */
void bind_isotp(int fd)
{
	const auto index = if_nametoindex("vcan0");
	if (!index || index > INT32_MAX) {
		throw std::runtime_error("missing ISO-TP bus");
	}
	sockaddr_can address{};
	address.can_family = AF_CAN;
	address.can_ifindex = static_cast<int>(index);
	address.can_addr.tp.rx_id = tp_request;
	address.can_addr.tp.tx_id = tp_response;
	check(bind(fd, reinterpret_cast<sockaddr *>(&address), sizeof(address)));
}

/** @brief 分段、流控和序号校验交给内核，每次就绪处理一个完整 PDU。 */
bool dispatch_isotp(int fd, Runtime &runtime)
{
	std::array<unsigned char, 128> buffer{};
	const auto count = recv(fd, buffer.data(), buffer.size(), MSG_TRUNC);
	if (count <= 0 || static_cast<std::size_t>(count) > buffer.size()) {
		return false;
	}
	constexpr auto hex = "0123456789ABCDEF";
	std::string request;
	request.reserve(2 * static_cast<std::size_t>(count));
	for (std::size_t i = 0; i < static_cast<std::size_t>(count); ++i) {
		request += hex[buffer[i] >> 4];
		request += hex[buffer[i] & 15];
	}
	const auto response = runtime.bus_diagnostic(request);
	if (response.empty()) {
		return true;
	}
	if (response.size() % 2 || response.size() > 2 * buffer.size()) {
		return false;
	}
	const auto size = response.size() / 2;
	for (std::size_t i = 0; i < size; ++i) {
		const auto first = response.data() + 2 * i;
		const auto result = std::from_chars(first, first + 2, buffer[i], 16);
		if (result.ec != std::errc{} || result.ptr != first + 2) {
			return false;
		}
	}
	return send(fd, buffer.data(), size, MSG_NOSIGNAL) == static_cast<ssize_t>(size);
}
}
