#include "RTE/faults.hpp"

namespace cp {
/** @brief 在发布恢复文件前验证故障块。
 * @param[in,out] state 由系统装配层持有的持久状态
 */
FaultManager::FaultManager(bsw::NvM &state) : memory(state)
{
	dem.restore(memory.diagnostics);
}

/** @brief 将诊断块与本轮业务状态合并到同一个检查点。 */
void FaultManager::save()
{
	memory.diagnostics = dem.encode();
	memory.changed = true;
}

/** @brief 只记录故障状态变化，是否需要存档由 Dem 判定。
 * @param[in] fault 故障位
 * @param[in] active 当前故障状态
 * @param[in] snapshot 同一调度时刻的冻结帧
 */
void FaultManager::report(Fault fault, bool active, const bsw::FreezeFrame &snapshot)
{
	if (active != ((dem.active() & static_cast<unsigned>(fault)) != 0)) {
		journal.append(snapshot.time_ms, fault, active);
		if (sink) {
			sink(snapshot.time_ms, fault, active);
		}
	}
	if (dem.set(fault, active, snapshot)) {
		save();
	}
}

/** @brief 仅清除已经恢复的历史故障。 */
void FaultManager::clear()
{
	if (dem.clear_recovered()) {
		save();
	}
}

/** @brief 更新调度健康状态。
 * @param[in] gap 周期间隔，单位毫秒
 * @return 允许喂狗时返回真
 */
bool FaultManager::check(Millis gap)
{
	watchdog.complete(gap);
	return !watchdog.overdue;
}
}
