#include "BSW/Communication/tunnel.hpp"
#include "BSW/Communication/canif.hpp"
#include <algorithm>

namespace cp::bsw {
/** @brief 编码单个 CAN 数据报，通知会话号跳过零。
 * @param[in] frame 已经匹配路由的帧
 * @param[in] medium 外层封装类型
 * @return 非法帧返回空包
 */
Datagram Tunnel::encode(const Frame &frame, Medium medium)
{
	Datagram packet;
	if (!CanIf::accepts(frame) || (medium != Medium::udp && medium != Medium::someip)) {
		return packet;
	}
	auto &p = packet.data;
	const unsigned offset = medium == Medium::someip ? 16U : 0U;
	if (offset) {
		outgoing = outgoing % 65535 + 1;
		p[0] = static_cast<std::uint8_t>(notification.service >> 8);
		p[1] = static_cast<std::uint8_t>(notification.service);
		p[2] = static_cast<std::uint8_t>(notification.event >> 8);
		p[3] = static_cast<std::uint8_t>(notification.event);
		p[7] = static_cast<std::uint8_t>(12 + frame.length);
		p[10] = static_cast<std::uint8_t>(outgoing >> 8);
		p[11] = static_cast<std::uint8_t>(outgoing);
		p[12] = 1;
		p[13] = 1;
		p[14] = 2;
	}
	p[offset] = static_cast<std::uint8_t>(frame.id >> 8);
	p[offset + 1] = static_cast<std::uint8_t>(frame.id);
	p[offset + 2] = static_cast<std::uint8_t>(frame.format);
	p[offset + 3] = static_cast<std::uint8_t>(frame.length);
	std::copy_n(frame.data.begin(), frame.length, p.begin() + offset + 4);
	packet.size = offset + 4 + frame.length;
	return packet;
}

/** @brief 严格检查头、长度及帧格式，畸形包不改变去重状态。
 * @param[in] bus 来源端口
 * @param[in] medium 配置的封装方式
 * @param[in] bytes 单个 UDP 数据报
 * @return 通过校验的输入帧或空
 */
std::optional<Frame> Tunnel::decode(char bus, Medium medium, std::span<const std::uint8_t> bytes)
{
	unsigned session = 0;
	if (medium == Medium::someip) {
		if (bytes.size() < 20 || bytes[0] * 256U + bytes[1] != notification.service ||
		    bytes[2] * 256U + bytes[3] != notification.event ||
		    bytes[4] || bytes[5] || bytes[6] || bytes[7] + 8U != bytes.size() || bytes[8] || bytes[9] ||
		    bytes[12] != 1 || bytes[13] != 1 || bytes[14] != 2 || bytes[15]) {
			return {};
		}
		session = bytes[10] * 256U + bytes[11];
		if (!session || incoming == session) {
			return {};
		}
		bytes = bytes.subspan(16);
	}
	if ((medium != Medium::udp && medium != Medium::someip) || bytes.size() < 4 || bytes[2] > 2 || bytes[3] + 4U != bytes.size()) {
		return {};
	}
	Frame frame{.id = bytes[0] * 256U + bytes[1], .length = bytes[3], .bus = bus,
		.format = static_cast<Format>(bytes[2])};
	if (!CanIf::accepts(frame)) {
		return {};
	}
	std::copy(bytes.begin() + 4, bytes.end(), frame.data.begin());
	incoming = session;
	return frame;
}
}
