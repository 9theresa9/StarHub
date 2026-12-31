#include "BSW/Diagnostics/relay.hpp"
#include <algorithm>

namespace cp::bsw {
/** @brief 输出带路由地址的诊断头，激活响应的地址顺序相反。
 * @param[out] out 有界发送区
 * @param[in] type 消息类型
 * @param[in] length 地址之后的数据长度
 */
void DiagnosticRelay::header(Writer &out, unsigned type, std::size_t length) const
{
	append_be(out, 0x02fd, 2);
	append_be(out, type, 2);
	append_be(out, length + 4, 4);
	append_be(out, type == 6 ? tester : selected, 2);
	append_be(out, type == 6 ? address : tester, 2);
}

/** @brief 仅允许单 DID 读取与按状态掩码查询故障码。
 * @param[out] out 激活回复或拒绝应答
 * @param[in] frame 完整的 DoIP 消息
 * @param[in] targets 有权共享本监听端点的扩展目标
 * @return 允许交给传输层的只读 PDU，其他情况为空
 */
View DiagnosticRelay::request(Writer &out, View frame, std::span<const DiagnosticLink> targets)
{
	selected = address;
	expected = {};
	if (frame.size() < 8 || read_be(frame.first(2)) != 0x02fd ||
	    read_be(frame.subspan(4, 4)) != frame.size() - 8) {
		return {};
	}
	const auto type = read_be(frame.subspan(2, 2));
	const auto body = frame.subspan(8);
	if (type == 5 && body.size() == 7) {
		active = read_be(body.first(2)) == tester && !read_be(body.subspan(2));
		header(out, 6, 5);
		out.push_back(active ? 0x10 : 0x00);
		append_be(out, 0, 4);
		return {};
	}
	if (type != 0x8001 || body.size() < 5) {
		return {};
	}
	const auto pdu = body.subspan(4);
	const bool source = active && read_be(body.first(2)) == tester;
	const auto destination = read_be(body.subspan(2, 2));
	const bool known = destination == address || std::any_of(targets.begin(), targets.end(), [&](const auto &link) {
		return link.address == destination && link.tester == tester;
	});
	if (!source || !known || pdu.size() != 3 || (pdu[0] != 0x22 && !(pdu[0] == 0x19 && pdu[1] == 2))) {
		header(out, 0x8003, 1);
		out.push_back(!source ? 2 : !known ? 3 : 6);
		return {};
	}
	selected = static_cast<unsigned>(destination);
	std::copy(pdu.begin(), pdu.end(), expected.begin());
	return pdu;
}

/** @brief 仅在传输层已接受 PDU 后确认。
 * @param[out] out 回复区
 * @param[in] accepted 是否已交付内核
 */
void DiagnosticRelay::acknowledge(Writer &out, bool accepted) const
{
	header(out, accepted ? 0x8002 : 0x8003, 1);
	out.push_back(accepted ? 0 : 8);
}

/** @brief 校验响应服务、子功能或 DID，禁止无关联上行。
 * @param[out] out 回复区
 * @param[in] pdu ISO-TP 重组结果
 * @return 成功封装一条响应时为真
 */
bool DiagnosticRelay::response(Writer &out, View pdu)
{
	if (!expected[0] || pdu.size() < 3 || pdu.size() > 512) {
		return false;
	}
	const bool negative = pdu.size() == 3 && pdu[0] == 0x7f && pdu[1] == expected[0];
	const bool positive = pdu[0] == expected[0] + 0x40 && pdu[1] == expected[1] &&
		(expected[0] != 0x22 || pdu[2] == expected[2]);
	if (!positive && !negative) {
		return false;
	}
	header(out, 0x8001, pdu.size());
	out.append(pdu);
	if (!negative || pdu[2] != 0x78) {
		expected = {};
	}
	return true;
}
}
