#include "BSW/Communication/canif.hpp"

namespace cp::bsw {
/** @brief 通过已绑定的发送端口交付一帧。
 * @param[in] frame 已完成目标选择的副本
 * @return 未绑定、离线或平台拒绝时返回假
 */
bool CanIf::send(const Frame &frame) const
{
	const bool sent = online && sender && sender(frame);
	if (observer) {
		observer(frame.bus, sent);
	}
	return sent;
}

/** @brief 校验经典 CAN 与 FD 数据帧，源通道许可交给路由表。
 * @param[in] f 原始输入
 * @return 标准标识符且数据长度合法时返回真
 */
bool CanIf::accepts(const Frame &f)
{
	return f.id < 2048 && !f.unsupported && valid_length(f.format, f.length);
}
}
