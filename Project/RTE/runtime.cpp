#include "RTE/runtime.hpp"
#include <utility>

namespace cp {
/** @brief 组装产品 RTE，调用方持有持久状态。
 * @param[in,out] state 经存储层恢复的 NvM 块
 * @param[in] verifier 回放模式使用的同步验签端口
 */
Runtime::Runtime(bsw::NvM &state, std::function<bool()> verifier)
	: updates(std::move(verifier)), faults(state), memory(state)
{
	path.on_loss([this](char bus) { invalidate_vehicle(bus); });
	path.on_tx_fault([this](bool active) { report(Fault::tx, active); });
}

/** @brief 合并当前电源、故障、紧急呼叫及会话条件。
 * @return 同一轮业务授权使用的条件快照
 */
Conditions Runtime::conditions() const
{
	return {power.mode, emergency.pending, !power.protected_supply && !(faults.diagnostics().active() & static_cast<unsigned>(Fault::supply)),
		session.state().session == Session::online,
		!vehicle.data.moving && !vehicle.data.impact && vehicle.data.speed.value_or(0) == 0,
		(require_speed || commands.policy == CommandPolicy::manage) && !vehicle.data.speed};
}

/** @brief 在同一时刻采样故障上下文。
 * @param[in] fault 故障位
 * @param[in] active 当前状态
 */
void Runtime::report(Fault fault, bool active)
{
	const auto &data = vehicle.data;
	faults.report(fault, active, {
		.time_ms = time_ms(),
		.mode = static_cast<unsigned>(power.mode),
		.supply_mv = data.millivolts,
		.speed = data.speed.value_or(-1),
		.soc = data.soc.value_or(-1)
	});
}

/** @brief 在事件边界切换版本，拒绝改变已绑定资源的候选表。
 * @param[in,out] plan 维护线程已校验且分配完毕的切换计划
 * @return 版本前进且接线一致时为真
 */
bool Runtime::reload_routes(bsw::PduR::Prepared &&plan)
{
	if (!path.routes().compatible(plan.table)) {
		return false;
	}
	path.install(std::move(plan));
	return true;
}

/** @brief 连接非阻塞发送端口。
 * @param[in] transmit 平台提供的收发回调
 */
void Runtime::set_transmitter(std::function<bool(const bsw::Frame &)> transmit)
{
	path.set_transmitter(std::move(transmit));
}

/** @brief 申请切换功能组，不绕过电源和总线控制。
 * @param[in] name 组名
 * @param[in] enabled 期望开关
 * @return 已知功能组返回真
 */
bool Runtime::route_group(std::string_view name, bool enabled)
{
	return power.request_group(name, enabled);
}

/** @brief 设置台架发送可用性。
 * @param[in] online 为假时模拟发送失败
 */
void Runtime::set_tx_online(bool online)
{
	path.set_tx_online(online);
}

/** @brief 到期任务先于相同时刻的外部输入。
 * @param[in] time 启动以来的毫秒数
 */
void Runtime::advance(Millis time)
{
	if (schedule.advance(time)) {
		dispatch();
	}
}

/** @brief 在通信客户端消费结果前更新链路状态。
 * @param[in] sample 调制解调器最新报告
 */
void Runtime::radio(Radio sample)
{
	network.observe(sample, time_ms());
	run_network();
}

/** @brief 仅推进无线网络及关联的会话链路。 */
void Runtime::run_network()
{
	if (network.enabled) {
		network.run(time_ms(), awake());
		if (session.needs_link() && !network.connected) {
			session.link(false, time_ms());
		} else if (session.needs_link() && !session.enabled()) {
			session.link(true, time_ms());
		}
	}
}

/** @brief 到期转发和总线恢复优先，纯路由输入可省略同毫秒的业务遍历。
 * @param[in] scope 调用者要求的最小调度范围
 */
void Runtime::dispatch(RunScope scope)
{
	const auto restored = path.advance(time_ms(), power.routing());
	for (std::size_t i = 0; i < restored.size(); ++i) {
		if (restored[i]) {
			report(bus_faults[i], false);
		}
	}
	if (schedule.release(scope)) {
		run_product();
	}
}

/** @brief 顺序调度车辆、电源、升级、业务和通信，保持单写者语义。 */
void Runtime::run_product()
{
	vehicle.run(time_ms(), power.mode, *this);
	if (updates.run(time_ms(), conditions())) {
		power.wake(time_ms());
	}
	if (power.run(time_ms(), emergency.pending || updates.state().state != Update::idle, session.state().outstanding.has_value())) {
		vehicle.invalidate();
		path.invalidate();
		session.link(false, time_ms());
	}
	if (peripheral.enabled) {
		peripheral.run(time_ms(), awake());
	}
	run_network();
	if (schedule.due(power.mode, memory.report_ms)) {
		publish(Event::periodic);
	}
	commands.run(time_ms(), conditions());
	session.run(time_ms(), memory, *this, output);
}
}
