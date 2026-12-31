#include "BSW/Communication/network.hpp"

namespace cp::bsw {
/** @brief 切换本地通信需求，重复释放不会推迟休眠。
 * @param[in] enable 是否需要维持通信
 * @param[in] now 单调毫秒
 */
void Network::request(bool enable, Millis now)
{
	if (requested != enable) {
		state = enable ? State::active : State::ready;
		changed = now;
		requested = enable;
		announced = false;
	}
}

/** @brief 仅允许其他节点的完整教学心跳唤醒本通道。
 * @param[in] frame 收到的管理报文
 * @param[in] timing 通道参数
 * @param[in] now 单调毫秒
 * @return 接受远端心跳时为真
 */
bool Network::accept(const Frame &frame, const NetworkTiming &timing, Millis now)
{
	if (frame.format != Format::classic || frame.length != 8 || frame.data[0] == timing.node) {
		return false;
	}
	for (unsigned i = 1; i < 8; ++i) {
		if (frame.data[i]) {
			return false;
		}
	}
	changed = now;
	state = requested ? State::active : State::ready;
	return true;
}

/** @brief 依次执行静默等待、预休眠与休眠，每轮最多发送一帧。
 * @param[in] bus 目标通道
 * @param[in] timing 网络周期
 * @param[in] now 单调毫秒
 * @param[in] online 电源及控制器许可
 * @param[in] port 非阻塞端口
 * @return 下一次心跳或状态转换时刻，无任务时为最大值
 */
Millis Network::advance(char bus, const NetworkTiming &timing, Millis now, bool online, const CanIf &port)
{
	if (!requested) {
		const auto elapsed = now - changed;
		state = elapsed < timing.timeout ? State::ready :
			elapsed - timing.timeout < timing.wait ? State::prepare : State::asleep;
		if (state == State::asleep) {
			return UINT64_MAX;
		}
		return changed + timing.timeout + (state == State::prepare ? timing.wait : 0);
	}
	if (!online) {
		return UINT64_MAX;
	}
	if (!announced || now - last >= timing.cycle) {
		Frame heartbeat{.id = timing.id, .length = 8, .bus = bus};
		heartbeat.data[0] = static_cast<std::uint8_t>(timing.node);
		if (port.send(heartbeat)) {
			++sent;
		} else {
			++errors;
		}
		last = announced ? now - ((now - last) % timing.cycle) : now;
		announced = true;
	}
	return last + timing.cycle;
}

/** @brief 返回本通道通信状态与管理报文计数。
 * @return 状态名、成功数及失败数
 */
std::string Network::status() const
{
	constexpr const char *names[] = {"ACTIVE", "READY", "PREPARE", "SLEEP"};
	return std::string(names[static_cast<unsigned>(state)]) + "/" +
		std::to_string(sent) + "/" + std::to_string(errors);
}
}
