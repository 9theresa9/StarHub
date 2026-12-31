#include "Platform/Linux/can/cantp.hpp"
#include "Platform/Linux/os/fd.hpp"
#include "RTE/runtime.hpp"
#include <array>
#include <charconv>
#include <linux/can.h>
#include <linux/can/isotp.h>
#include <stdexcept>
#include <sys/socket.h>

namespace cp::host {
/** @brief 在已验证的虚拟通道上绑定台架物理寻址。
 * @param[in] fd ISO-TP 套接字
 * @param[in] index 已校验的接口编号
 * @param[in] link 本地诊断寻址参数
 */
void bind_isotp(int fd, int index, const bsw::LocalDiagnostic &link)
{
	if (index <= 0) {
		throw std::runtime_error("missing ISO-TP bus");
	}
	sockaddr_can address{};
	address.can_family = AF_CAN;
	address.can_ifindex = index;
	address.can_addr.tp.rx_id = link.request;
	address.can_addr.tp.tx_id = link.response;
	check(bind(fd, reinterpret_cast<sockaddr *>(&address), sizeof(address)));
}

/** @brief 分段、流控和序号校验交给内核，每次就绪处理一个完整 PDU。
 * @param[in] fd 已绑定的 ISO-TP 描述符
 * @param[in,out] runtime 本地诊断会话入口
 * @return 长度异常、读写错误时返回假
 */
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
