#include "RTE/update.hpp"

namespace cp {
/** @brief 验签完成后重新检查车辆状态，不允许已取消的任务进入试运行。
 * @param[in] valid 验签结果
 * @param[in] now 单调毫秒
 * @param[in] conditions 当前授权条件
 * @return 状态迁移或拒绝原因
 */
UpdateFlow::Result UpdateFlow::apply(bool valid, Millis now, Conditions conditions)
{
	if (component.state != Update::downloading) {
		return Result::refused;
	}
	if (!valid) {
		component.request(UpdateRequest::cancel, now, conditions);
		return Result::invalid_image;
	}
	return component.request(UpdateRequest::ready, now, conditions) ? Result::applied : Result::refused;
}

/** @brief 由同一个端口为本地和远程升级请求选择验签方式。
 * @param[in] action 升级操作
 * @param[in] source 请求来源
 * @param[in] now 单调毫秒
 * @param[in] conditions 当前车辆和通信状态
 * @return 已执行、等待后台结果或拒绝
 */
UpdateFlow::Result UpdateFlow::request(UpdateRequest action, Source source, Millis now, Conditions conditions)
{
	if (pending && action != UpdateRequest::cancel) {
		return Result::refused;
	}
	if (action != UpdateRequest::ready) {
		return component.request(action, now, conditions) ? Result::applied : Result::refused;
	}
	if (component.state != Update::downloading || !conditions.update_allowed() || !conditions.connected) {
		return Result::refused;
	}
	if (!enqueue) {
		return apply(verify && verify(), now, conditions);
	}
	if (!enqueue()) {
		return Result::refused;
	}
	pending = source;
	return Result::pending;
}

/** @brief 消费一次完成事件。取消后仍须等待原结果以免串入下一任务。
 * @param[in] valid 文件签名校验结果
 * @param[in] authorized 当前请求来源是否仍获授权
 * @param[in] now 单调毫秒
 * @param[in] conditions 当前授权条件
 * @return 最终执行结果
 */
UpdateFlow::Result UpdateFlow::complete(bool valid, bool authorized, Millis now, Conditions conditions)
{
	if (!std::exchange(pending, std::nullopt) || !authorized) {
		return Result::refused;
	}
	return apply(valid, now, conditions);
}
}
