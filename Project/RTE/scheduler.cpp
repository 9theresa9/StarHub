#include "RTE/scheduler.hpp"
#include <stdexcept>

namespace cp {
/** @brief 校验单调性，为最长业务定时器预留时间范围。
 * @param[in] time_ms 从启动算起的毫秒数
 * @return 首次调度或时间变化时为真，同毫秒的外部输入仍逐条处理
 * @throws std::runtime_error 时间倒退或溢出
 */
bool Scheduler::advance(Millis time_ms)
{
	if (time_ms < current || time_ms > max_time_ms) {
		throw std::runtime_error("invalid scheduler time");
	}
	if (time_ms == current && releases) {
		++same_time;
		return false;
	}
	current = time_ms;
	return true;
}

/** @brief 在路由推进之后选择本轮 runnable，信号撤销优先于批量转发。
 * @param[in] scope 本次输入的最小处理范围
 * @return 需要调度产品应用时为真
 */
bool Scheduler::release(RunScope scope)
{
	++releases;
	if (pending || scope == RunScope::product) {
		pending = false;
		return true;
	}
	++routing_only;
	return false;
}

/** @brief 从当前时刻重新设置周期。
 * @param[in] interval_ms 已校验的毫秒周期
 */
void Scheduler::arm(Millis interval_ms)
{
	next_report = current + interval_ms;
}

/** @brief 同一时刻多次调度只释放一次，跨过多个周期时不补发突发流量。
 * @param[in] mode 当前电源模式
 * @param[in] interval_ms 下一次上报周期，单位毫秒
 * @return 需要发布周期事件时返回真
 */
bool Scheduler::due(Mode mode, Millis interval_ms)
{
	if (mode != Mode::driving || current < next_report) {
		return false;
	}
	arm(interval_ms);
	return true;
}
}
