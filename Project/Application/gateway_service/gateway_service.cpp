#include "Application/gateway_service/gateway_service.hpp"
#include <algorithm>

namespace cp::asw {
/** @brief 汇总采集与路由结果，部分失败的输入归入失败类。
 * @param[in] result 一次接收的完整结算结果
 * @note 过滤、离线和组禁用均不能清除发送故障。
 */
void Gateway::observe(const RouteResult &result)
{
	++rx;
	switch (result.state) {
		case RouteState::rejected:
		{
			++rejected;
			break;
		}

		case RouteState::unmatched:
		{
			++unmatched;
			break;
		}

		case RouteState::observed:
		{
			++observed;
			break;
		}

		case RouteState::bad_length:
		{
			++bad_length;
			break;
		}

		case RouteState::blocked:
		{
			++blocked;
			break;
		}

		case RouteState::forwarded:
		{
			++tx;
			break;
		}

		case RouteState::failed:
		{
			++failed;
			break;
		}
	}
	if (result.acquisition.state == DecodeState::collected) {
		++collected;
	} else if (result.acquisition.state == DecodeState::bad_length) {
		++decode_errors;
	}
	for (std::size_t i = 0; i < ports.size(); ++i) {
		if (result.delivery[i] == Delivery::blocked) {
			++ports[i].inhibited;
		}
	}
}

/** @brief 按实际尝试统计所有发送源，同出口成功才恢复故障。
 * @param[in] index 出口序号
 * @param[in] sent 本次投递结果
 * @return 此出口的故障状态是否改变
 */
bool Gateway::delivery(std::size_t index, bool sent)
{
	auto &port = ports.at(index);
	if (sent) {
		++port.sent;
	} else {
		++port.errors;
	}
	const bool changed = port.tx_fault == sent;
	port.tx_fault = !sent;
	return changed;
}

/** @brief 检查所有出口。
 * @return 任意出口仍有发送故障时返回真
 */
bool Gateway::tx_fault() const
{
	return std::any_of(ports.begin(), ports.end(), [](const auto &port) { return port.tx_fault; });
}

/** @brief 核对输入守恒和采集上限。
 * @return 帧数没有重计或漏计时返回真
 */
bool Gateway::consistent() const
{
	return rx == rejected + unmatched + observed + bad_length + blocked + tx + failed &&
	       collected + decode_errors <= rx - rejected;
}
}
