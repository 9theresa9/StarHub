#include "Application/peripheral_service/peripheral_service.hpp"

namespace cp::asw {
/** @brief 检查外设电量范围并按迟滞阈值更新低电告警。
 * @param[in] value 外设质量及电量百分比
 * @param[in] now 采样时刻，单调毫秒
 */
void PeripheralService::observe(PeripheralSample value, Millis now)
{
	if (suspended || !enabled) {
		return;
	}
	if (value.state == PeripheralState::ready && (value.percent < 0 || value.percent > 100)) {
		value = {PeripheralState::error};
	}
	if (value.state == PeripheralState::ready) {
		++samples;
		low = value.percent <= 15 || (low && value.percent < 20);
		valid_until = now + 15000;
	} else {
		if (value.state == PeripheralState::error) {
			++failures;
		}
		value.percent = -1;
		low = false;
	}
	latest = value;
}

/** @brief 休眠时清空观测，唤醒时检查样本是否过期。
 * @param[in] now 单调毫秒
 * @param[in] awake 当前整机是否唤醒
 */
void PeripheralService::run(Millis now, bool awake)
{
	suspended = !awake;
	if (suspended) {
		latest = {};
		low = false;
	} else if (latest.state == PeripheralState::ready && now >= valid_until) {
		observe({PeripheralState::stale}, now);
	}
}

/** @brief 查询外设数据质量与可用性。
 * @return 生命周期静态的状态名称
 */
std::string_view PeripheralService::state() const
{
	if (!enabled) {
		return "DISABLED";
	}
	if (suspended) {
		return "SLEEP";
	}
	switch (latest.state) {
		case PeripheralState::offline:
		{
			return "OFFLINE";
		}

		case PeripheralState::blocked:
		{
			return "BLOCKED";
		}

		case PeripheralState::waiting:
		{
			return "WAITING";
		}

		case PeripheralState::ready:
		{
			return "READY";
		}

		case PeripheralState::stale:
		{
			return "STALE";
		}

		case PeripheralState::error:
		{
			return "ERROR";
		}
	}
	return "ERROR";
}
}
