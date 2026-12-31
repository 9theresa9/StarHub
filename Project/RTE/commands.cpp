#include "RTE/runtime.hpp"
#include <sstream>

namespace cp {
/** @brief 将业务结果与已执行序号放在同一个持久化快照中。
 * @param[in] result 回执内容
 */
void Runtime::save_command(std::string result)
{
	memory.command_result = std::move(result);
	++memory.command_id;
	memory.changed = true;
}

/** @brief 生成当前会话的轮询请求。
 * @return 有上传、验签或未登录时返回空
 */
std::optional<SessionRequest> Runtime::command_poll() const
{
	if (updates.waiting() || commands.policy == CommandPolicy::disabled || session.state().session != Session::online ||
	    session.state().outstanding || !transport_ready()) {
		return {};
	}
	return SessionRequest{MessageKind::poll, memory.command_id, 0, memory.command_result};
}

/** @brief 事件线程依据最新车辆状态授权并执行业务命令。
 * @param[in] previous 对端已确认的上一命令序号
 * @param[in] text 经过通信层格式检查的命令
 * @return 命令已受理时返回真，验签结果异步交付
 */
bool Runtime::accept_command(std::uint64_t previous, std::string_view text)
{
	if (updates.waiting() || previous != memory.command_id || previous == UINT64_MAX || !transport_ready() ||
	    commands.policy == CommandPolicy::disabled || session.state().session != Session::online) {
		return false;
	}
	const auto &data = vehicle.data;
	const auto command = commands.authorize(text, conditions());
	using asw::Operation;
	std::ostringstream reply;
	switch (command.operation) {
		case Operation::vehicle:
		{
			reply << "OK VEHICLE mode=" << int(power.mode) << " speed=" << data.speed.value_or(-1)
			      << " soc=" << data.soc.value_or(-1) << " charge=" << data.charge.value_or(-1)
			      << " mv=" << data.millivolts << " moving=" << data.moving << " sos=" << emergency.pending;
			break;
		}

		case Operation::faults:
		{
			reply << "OK DTC active=" << faults.diagnostics().active() << " history=" << faults.diagnostics().history();
			break;
		}

		case Operation::trip:
		{
			reply << "OK TRIP id=" << vehicle.trip << " ms=" << vehicle.elapsed
			      << " meters=" << vehicle.distance_units / 360000;
			break;
		}

		case Operation::report:
		{
			memory.report_ms = command.value;
			[[fallthrough]];
		}

		case Operation::config:
		{
			reply << "OK CONFIG report_ms=" << memory.report_ms;
			break;
		}

		case Operation::update:
		{
			reply << "OK OTA state=" << int(updates.state().state) << " commits=" << updates.state().commits
			      << " aborts=" << updates.state().aborts;
			break;
		}

		case Operation::begin:
		case Operation::ready:
		case Operation::cancel:
		{
			const auto action = command.operation == Operation::begin ? UpdateRequest::begin :
				command.operation == Operation::ready ? UpdateRequest::ready : UpdateRequest::cancel;
			const auto result = updates.request(action, UpdateFlow::Source::remote, time_ms(), conditions());
			const bool accepted = update_result(result);
			if (result == UpdateFlow::Result::pending) {
				return true;
			}
			reply << (accepted ? "OK" : "FAILED") << " OTA state=" << int(updates.state().state);
			break;
		}

		case Operation::find:
		{
			commands.find(time_ms());
			reply << "OK VIRTUAL_FIND duration_ms=5000";
			break;
		}

		case Operation::invalid:
		{
			reply << "INVALID";
			break;
		}

		case Operation::denied:
		{
			++commands.denied;
			reply << "DENIED";
			break;
		}
	}
	save_command(reply.str());
	return true;
}
}
