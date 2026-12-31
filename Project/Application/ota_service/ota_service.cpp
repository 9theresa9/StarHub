#include "Application/ota_service/ota_service.hpp"

namespace cp::asw {
/** @brief 受理升级状态迁移，试运行确认仍要求有效驻车条件。
 * @param[in] action 请求的操作
 * @param[in] now 单调毫秒
 * @param[in] c RTE 条件快照
 * @return 发生合法状态迁移时为真
 */
bool Upgrade::request(UpdateRequest action, Millis now, Conditions c)
{
	if (action == UpdateRequest::begin && state == Update::idle && c.update_allowed() && c.connected) {
		state = Update::downloading;
		deadline = now + 60000;
	} else if (action == UpdateRequest::ready && state == Update::downloading && c.update_allowed() && c.connected) {
		state = Update::trial;
		deadline = now + 30000;
	} else if (action == UpdateRequest::confirm && state == Update::trial && c.update_allowed()) {
		++commits;
		state = Update::idle;
	} else if (action == UpdateRequest::cancel && state != Update::idle) {
		++aborts;
		state = Update::idle;
	} else {
		return false;
	}
	return true;
}

/** @brief 检查超时、连接与车辆条件，失效时取消在途升级。
 * @param[in] now 单调毫秒
 * @param[in] c RTE 条件快照
 * @return 本轮自动取消时为真
 */
bool Upgrade::run(Millis now, Conditions c)
{
	if (state != Update::idle && (now >= deadline || !c.update_allowed() ||
	    (state == Update::downloading && !c.connected))) {
		return request(UpdateRequest::cancel, now, c);
	}
	return false;
}
}
