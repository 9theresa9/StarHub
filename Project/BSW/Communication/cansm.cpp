#include "BSW/Communication/cansm.hpp"

namespace cp::bsw {
/** @brief 查询控制器状态。
 * @return 状态的稳定文本表示
 */
std::string_view CanSM::label() const
{
	switch (state) {
		case State::online:
		{
			return "ONLINE";
		}

		case State::off:
		{
			return "BUS_OFF";
		}

		case State::settling:
		{
			return "SETTLING";
		}
	}
	return "UNKNOWN";
}

/** @brief 接收驱动事件，重复离线不重复计数。
 * @param[in] event 总线故障或驱动重启确认
 * @param[in] now 单调时间，单位毫秒
 */
void CanSM::signal(BusEvent event, Millis now)
{
	if (event == BusEvent::off && state != State::off) {
		state = State::off;
		++failures;
	} else if (event == BusEvent::restarted && state == State::off) {
		state = State::settling;
		resume_at = now + 100;
	}
}

/** @brief 检查重启后的 100 毫秒稳定期。
 * @param[in] now 单调时间，单位毫秒
 * @return 仅本次转入在线状态时返回真
 */
bool CanSM::advance(Millis now)
{
	if (state != State::settling || now < resume_at) {
		return false;
	}
	state = State::online;
	return true;
}
}
