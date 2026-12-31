#include "RTE/runtime.hpp"

namespace cp {
/** @brief 启动时连接记录仪，回调在单写者线程内执行。
 * @param[in] bench 台架收发帧
 * @param[in] trigger 事件触发回调，可为空
 * @param[in] status_reader 状态读取回调
 */
void Runtime::connect_recorder(decltype(record_bench) bench, decltype(record_trigger) trigger,
			       decltype(record_status) status_reader)
{
	record_bench = std::move(bench);
	record_trigger = std::move(trigger);
	record_status = std::move(status_reader);
}

/** @brief 台架旁路记录，不影响白名单判定。
 * @param[in] frame 台架帧
 * @param[in] tx 是否为发送方向
 */
void Runtime::record(const bsw::Frame &frame, bool tx) const
{
	if (record_bench) {
		record_bench(frame, time_ms(), tx);
	}
}

/** @brief 单写者将应用事件与同周期车辆快照入队。
 * @param[in] event 应用发布的事件类型
 */
void Runtime::publish(Event event)
{
	if (record_trigger && (event == Event::impact || event == Event::sos)) {
		record_trigger(event == Event::impact ? Trigger::impact : Trigger::sos, time_ms());
	}
	if (!memory.push(vehicle.event_record(event, time_ms(), power.mode, faults.diagnostics().active()))) {
		report(Fault::full, true);
	}
}

/** @brief 只清除故障端口负责的角色，零速样本必须重新观测。
 * @param[in] bus 来源端口
 */
void Runtime::invalidate_vehicle(char bus)
{
	const auto roles = path.signal_roles(bus);
	require_speed |= roles[static_cast<unsigned>(Signal::speed)];
	vehicle.invalidate(roles);
	schedule.request_product();
	if (bus == routes().isotp().bus) {
		bus_dcm = {};
	}
}

/** @brief 更新控制器状态与对应的配置诊断事件。
 * @param[in] bus 逻辑通道
 * @param[in] event 驱动报告的故障或重启事件
 */
void Runtime::bus_event(char bus, bsw::BusEvent event)
{
	if (!routes().contains(bus)) {
		return;
	}
	path.signal(bus, event, time_ms());
	const bool offline = !path.controller(bus).online();
	report(bus_faults[bsw::bus_index(bus)], offline);
}

/** @brief 结算看门狗周期并报告超时。
 * @param[in] gap 两个已完成周期间隔，单位毫秒
 * @return 调度健康时返回真
 */
bool Runtime::checkpoint(Millis gap)
{
	const bool healthy = faults.check(gap);
	report(Fault::deadline, !healthy);
	return healthy;
}

/** @brief 先完成转发，再交付同一输入产生的采样。
 * @param[in] frame 带逻辑源通道的原始帧
 * @return 采集或撤销车辆样本时结束批量接收并运行产品任务
 * @note 无发送尝试时保留已有 TX 故障。
 */
RunScope Runtime::can(const bsw::Frame &frame)
{
	const auto result = path.receive(frame, power.routing(), time_ms());
	for (const auto &sample : result.acquisition.samples) {
		if (sample) {
			require_speed |= sample->signal == Signal::speed;
			vehicle.receive(*sample, time_ms(), *this);
			schedule.request_product();
		}
	}
	return schedule.product_pending() ? RunScope::product : RunScope::routing;
}

/** @brief 点火边沿启动行程和周期上报，关闭时发布总结。
 * @param[in] active 点火输入是否有效
 */
void Runtime::ignition(bool active)
{
	if (power.ignition(active, time_ms())) {
		if (active) {
			vehicle.start_trip(time_ms());
			schedule.arm(memory.report_ms);
		}
		publish(active ? Event::power : Event::trip_end);
	}
}

/** @brief 将附件电源边沿送给模式仲裁器。
 * @param[in] active 附件是否开启
 * @return 当前电源条件允许该请求时返回真
 */
bool Runtime::accessory(bool active)
{
	const bool changed = power.accessory != active;
	if (!power.acc(active, time_ms())) {
		return false;
	}
	if (changed) {
		publish(Event::power);
	}
	return true;
}

/** @brief 检查外部唤醒源。
 * @param[in] source 唤醒来源名称
 * @return 满足唤醒条件时返回真
 */
bool Runtime::wake(std::string_view source)
{
	if (power.protected_supply || (source != "CAN" && source != "CELL")) {
		return false;
	}
	power.wake(time_ms(), source == "CAN" ? "CAN" : "CELL");
	return true;
}

/** @brief 设置相对唤醒时刻。
 * @param[in] delay 延迟毫秒数，零表示取消
 * @return 参数合法且请求生效时返回真
 */
bool Runtime::wake_timer(Millis delay)
{
	if (delay > 60000) {
		return false;
	}
	power.timer = delay ? time_ms() + delay : 0;
	return true;
}

/** @brief 传递已校验的位置观测。
 * @param[in] fix 经纬度，单位为千万分之一度
 */
void Runtime::location(Position fix)
{
	vehicle.locate(fix, time_ms(), *this);
}

/** @brief 设置车辆地理围栏。
 * @param[in] bounds 经纬度矩形范围
 */
void Runtime::fence(Fence bounds)
{
	vehicle.configure(bounds);
}

/** @brief 向车辆组件交付惯性观测。
 * @param[in] sample 三轴加速度，单位 mg
 */
void Runtime::acceleration(Acceleration sample)
{
	vehicle.motion(sample, *this);
}

/** @brief 同步供电仲裁和车辆供电状态。
 * @param[in] mv 电源电压，单位毫伏
 */
void Runtime::supply(int mv)
{
	power.supply(mv, time_ms());
	vehicle.supply(mv, *this);
}

/** @brief 处理紧急呼叫输入与电源唤醒。
 * @param[in] active SOS 输入是否有效
 */
void Runtime::sos(bool active)
{
	if (active) {
		power.wake(time_ms(), "SOS");
		emergency.trigger(*this);
		output.emplace_back("SOS_LOCAL");
	} else {
		emergency.pending = false;
	}
}

/** @brief 选择蜂窝观测来源。
 * @param[in] simulated 为真时允许台架输入
 */
void Runtime::enable_modem(bool simulated)
{
	network.enabled = true;
	network.simulated = simulated;
}

/** @brief 向虚拟外设交付观测。
 * @param[in] sample 外设状态与电量百分比
 * @return 当前允许模拟输入时返回真
 */
bool Runtime::simulate_peripheral(PeripheralSample sample)
{
	if (!peripheral.simulated || !awake()) {
		return false;
	}
	peripheral_sample(sample);
	return true;
}

/** @brief 解析虚拟蜂窝状态迁移。
 * @param[in] action 台架动作名
 * @param[in] signal 质量百分比，负值表示状态动作
 * @return 迁移条件满足时返回真
 */
bool Runtime::simulate_radio(std::string_view action, int signal)
{
	if (!network.simulated || !awake()) {
		return false;
	}
	auto state = network.radio;
	if (signal >= 0) {
		if (signal > 100 || (action != "LTE" && action != "NR")) {
			return false;
		}
		state.access = action == "LTE" ? Access::lte : Access::nr;
		state.signal = signal;
	} else if (action == "UP" && network.dial_requested()) {
		state.bearer = true;
	} else if (action == "DOWN" && network.connected) {
		state.bearer = false;
	} else if (action == "FAIL" && network.dial_requested()) {
		state.failed = true;
	} else if (action == "NO_SIM" || action == "LOCKED" || action == "SEARCH") {
		state = {action == "NO_SIM" ? Access::absent : action == "LOCKED" ? Access::locked : Access::searching};
	} else {
		return false;
	}
	network.observe(state, time_ms());
	return true;
}

/** @brief 接收链路状态，休眠或网络未就绪时拒绝上线。
 * @param[in] up 链路是否可用
 * @return 状态已交给会话管理器时返回真
 */
bool Runtime::link(bool up)
{
	if (up && !transport_ready()) {
		return false;
	}
	session.link(up, time_ms());
	return true;
}

/** @brief 确认当前登录事务。
 * @return 会话进入在线状态时返回真
 */
bool Runtime::login()
{
	return session.login(time_ms());
}

/** @brief 将上报回执交给统一会话。
 * @param[in] seq 已确认的记录序号
 * @return 匹配在途记录且完成出队时返回真
 */
bool Runtime::ack(std::uint64_t seq)
{
	return session.ack(seq, memory, *this);
}

/** @brief 将升级端口的结果分发到电源和台架输出。
 * @param[in] result 请求或异步完成的结果
 * @return 已执行或已提交时为真
 */
bool Runtime::update_result(UpdateFlow::Result result)
{
	if (result == UpdateFlow::Result::applied || result == UpdateFlow::Result::invalid_image) {
		power.wake(time_ms());
	}
	if (result == UpdateFlow::Result::invalid_image) {
		output.emplace_back("OTA VERIFY_FAILED");
	}
	return result == UpdateFlow::Result::applied || result == UpdateFlow::Result::pending;
}

/** @brief 重新检查远程授权，按原请求来源返回唯一结果。
 * @param[in] valid 工作线程的签名校验结果
 * @return 本机命令的最终状态，远程命令或已失效的结果返回空
 */
std::optional<bool> Runtime::image_result(bool valid)
{
	const auto origin = updates.waiting();
	if (!origin) {
		return {};
	}
	const bool local = *origin == UpdateFlow::Source::local;
	const bool allowed = local || (transport_ready() &&
		commands.authorize("OTA READY", conditions()).operation == asw::Operation::ready);
	const bool applied = update_result(updates.complete(valid, allowed, time_ms(), conditions()));
	if (local) {
		return applied;
	}
	save_command(std::string(applied ? "OK" : "FAILED") + " OTA state=" + std::to_string(int(updates.state().state)));
	return {};
}

/** @brief 通过升级端口执行本机请求。
 * @param[in] request 升级状态机请求
 * @return 已受理时为真
 */
bool Runtime::ota(UpdateRequest request)
{
	return update_result(updates.request(request, UpdateFlow::Source::local, time_ms(), conditions()));
}

/** @brief 记录并拒绝旧台架的未授权控制请求。
 */
void Runtime::deny_control()
{
	++denied;
	output.emplace_back("DENIED");
}
}
