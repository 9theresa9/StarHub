#include "Application/command_service/command_service.hpp"
#include <charconv>
#include <utility>

namespace cp::asw {
/** @brief 查询当前远程命令授权等级。
 * @return 生命周期静态的状态名称
 */
std::string_view CommandService::name() const
{
	switch (policy) {
		case CommandPolicy::read:
		{
			return "read";
		}

		case CommandPolicy::manage:
		{
			return "manage";
		}

		case CommandPolicy::bench:
		{
			return "bench";
		}

		default:
		{
			return "disabled";
		}
	}
}

/** @brief 使用统一条件快照校验操作和权限，取消请求无需再次满足升级条件。
 * @param[in] text 完整的业务命令
 * @param[in] state RTE 在事件边界采集的条件
 * @return 类型化操作或拒绝原因
 */
Command CommandService::authorize(std::string_view text, Conditions state) const
{
	if (policy == CommandPolicy::disabled || !state.connected || state.mode == Mode::sleep) {
		return {Operation::denied};
	}
	static constexpr std::array queries{
		std::pair{"GET VEHICLE", Operation::vehicle}, std::pair{"GET DTC", Operation::faults},
		std::pair{"GET TRIP", Operation::trip}, std::pair{"GET CONFIG", Operation::config},
		std::pair{"GET OTA", Operation::update}
	};
	for (const auto &[name_text, operation] : queries) {
		if (text == name_text) {
			return {operation};
		}
	}
	if (policy == CommandPolicy::read) {
		return {Operation::denied};
	}
	if (text == "OTA CANCEL") {
		return {Operation::cancel};
	}
	if (!state.stopped()) {
		return {Operation::denied};
	}
	constexpr std::string_view prefix = "SET REPORT_MS ";
	if (text.starts_with(prefix)) {
		text.remove_prefix(prefix.size());
		unsigned value = 0;
		const auto end = text.data() + text.size();
		const auto parsed = std::from_chars(text.data(), end, value);
		if (parsed.ec != std::errc{} || parsed.ptr != end || value < 1000 || value > 60000) {
			return {Operation::invalid};
		}
		return {Operation::report, value};
	}
	// 管理模式的升级必须有有效的零车速观测。仅独立台架允许省略车速输入。
	if ((text == "OTA BEGIN" || text == "OTA READY") &&
	    !state.update_allowed()) {
		return {Operation::denied};
	}
	if (text == "OTA BEGIN") {
		return {Operation::begin};
	}
	if (text == "OTA READY") {
		return {Operation::ready};
	}
	if (text == "CONTROL FIND" && policy == CommandPolicy::bench) {
		return {Operation::find};
	}
	return {Operation::denied};
}

/** @brief 超时、断开或驶离驻车状态时结束模拟寻车。
 * @param[in] now 单调毫秒
 * @param[in] state 本轮车辆条件
 */
void CommandService::run(Millis now, Conditions state)
{
	if (find_until && (now >= find_until || !state.connected || !state.stopped())) {
		find_until = 0;
	}
}
}
