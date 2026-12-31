#include "RTE/gateway.hpp"
#include "BSW/Communication/com.hpp"
#include <stdexcept>
#include <utility>

namespace cp {
/** @brief 在两个入口共用的初始化路径上校验合成车型。 */
GatewayPath::GatewayPath()
{
	available.fill(true);
	router.on_sleep([this](char bus) { revoke(bus); });
	router.observe([this](char bus, bool sent) {
		if (counters.delivery(bsw::bus_index(bus), sent) && report_tx) {
			report_tx(counters.tx_fault());
		}
	});
	if (!bsw::valid(bsw::profile())) {
		throw std::runtime_error("invalid vehicle profile");
	}
}

/** @brief 安装已经完成环路检查的路由表。
 * @param[in] table 启动期策略，必须在打开接口前安装
 */
void GatewayPath::configure(bsw::RouteTable table)
{
	router.configure(std::move(table));
	configured = true;
}

/** @brief 安装一份矩阵，同一业务量只能由一个采集源发布。
 * @param[in] data 导出的信号矩阵
 * @param[in] bus 显式源通道，零表示使用唯一采集源
 * @throws std::invalid_argument 配置有歧义、角色冲突或来源未授权
 */
void GatewayPath::load_signals(std::string_view data, char bus)
{
	if (!configured) {
		router.configure(bsw::RouteTable(false));
	}
	if (!bus) {
		for (const auto source : bsw::bus_names) {
			if (routes().collects(source)) {
				if (bus) {
					throw std::invalid_argument("multiple collectors require per-bus matrices");
				}
				bus = source;
			}
		}
		// 单矩阵无 COLLECT 时仍验证文件，不授权采集和转发。
		if (!bus) {
			static_cast<void>(bsw::Database(data));
			return;
		}
	}
	if (!routes().collects(bus) || matrices[bsw::bus_index(bus)]) {
		throw std::invalid_argument("invalid matrix binding");
	}
	bsw::Database candidate(data);
	for (const auto &matrix : matrices) {
		if (matrix) {
			for (std::size_t i = 0; i < candidate.bindings().size(); ++i) {
				if (matrix->bindings()[i] && candidate.bindings()[i]) {
					throw std::invalid_argument("duplicate vehicle signal role");
				}
			}
		}
	}
	matrices[bsw::bus_index(bus)].emplace(std::move(candidate));
	++matrix_count;
}

/** @brief 多源配置必须显式指定全部矩阵，禁止合成信号混入。
 * @throws std::invalid_argument 缺少已声明采集源的矩阵
 */
void GatewayPath::validate_signals() const
{
	std::size_t count = 0;
	for (const auto bus : bsw::bus_names) {
		if (routes().collects(bus)) {
			++count;
		}
	}
	if (count > 1 && count != matrix_count) {
		throw std::invalid_argument("missing signal matrix");
	}
}

/** @brief 返回该通道独占的车辆角色。
 * @param[in] bus 采集通道
 * @return 未授权采集时为空掩码
 */
SignalMask GatewayPath::signal_roles(char bus) const
{
	if (!routes().collects(bus)) {
		return {};
	}
	const auto &matrix = matrices[bsw::bus_index(bus)];
	return matrix ? matrix->bindings() : SignalMask{true, true, true};
}

/** @brief 撤销指定来源的信号与所有受影响的周期副本。
 * @param[in] bus 已声明的逻辑通道
 */
void GatewayPath::invalidate_samples(char bus)
{
	router.isolate(bus);
	revoke(bus);
}

/** @brief 在同一事件内撤销矩阵样本，并通知业务端口清空其发布的角色。
 * @param[in] bus 已隔离的逻辑通道
 */
void GatewayPath::revoke(char bus)
{
	if (lost) {
		lost(bus);
	}
	if (auto &matrix = matrices.at(bsw::bus_index(bus))) {
		matrix->invalidate();
	}
}

/** @brief 休眠时使缓存的信号失效。 */
void GatewayPath::invalidate()
{
	router.invalidate();
	for (auto &matrix : matrices) {
		if (matrix) {
			matrix->invalidate();
		}
	}
}

/** @brief 单矩阵支持裸名称，多矩阵要求使用通道前缀。
 * @param[in] name 信号名，可带 A: 等前缀
 * @param[in] now 单调时间，单位毫秒
 * @return 名称未知或未指定来源时返回空串
 */
std::string GatewayPath::signal_value(std::string_view name, Millis now) const
{
	const bool qualified = name.size() > 2 && name[1] == ':';
	if (!qualified && matrix_count != 1) {
		return {};
	}
	for (const auto bus : bsw::bus_names) {
		const auto &matrix = matrices[bsw::bus_index(bus)];
		if (matrix && (!qualified || name.front() == bus)) {
			const auto key = qualified ? name.substr(2) : name;
			auto row = matrix->query(key, now, online(bus));
			if (qualified && !row.empty()) {
				row.insert(7, name.substr(0, 2));
			}
			return row;
		}
	}
	return {};
}

/** @brief 注入平台发送端口。
 * @param[in] transmit 接受目标帧并立即返回投递结果的回调
 */
void GatewayPath::set_transmitter(std::function<bool(const bsw::Frame &)> transmit)
{
	router.connect(std::move(transmit));
}

/** @brief 端口重新挂接不能解除控制器的 Bus-Off，也不能恢复旧样本。
 * @param[in] bus 设备绑定的逻辑通道
 * @param[in] state 驱动暂停或恢复边沿
 */
void GatewayPath::port_state(char bus, PortState state)
{
	if (!routes().contains(bus)) {
		return;
	}
	const auto index = bsw::bus_index(bus);
	const bool down = state == PortState::paused;
	if (paused[index] != down) {
		paused[index] = down;
		available[index] = !down && buses[index].online();
		if (down) {
			invalidate_samples(bus);
		}
	}
}

/** @brief 只更新产生事件的控制器。
 * @param[in] bus 逻辑通道
 * @param[in] event 驱动事件
 * @param[in] now 单调时间，单位毫秒
 */
void GatewayPath::signal(char bus, bsw::BusEvent event, Millis now)
{
	if (routes().contains(bus)) {
		const auto index = bsw::bus_index(bus);
		const bool was_online = buses[index].online();
		buses[index].signal(event, now);
		if (was_online && !buses[index].online()) {
			available[index] = false;
			++offline;
			invalidate_samples(bus);
		}
	}
}

/** @brief 推进各控制器的重启观察窗口。
 * @param[in] now 单调时间，单位毫秒
 * @return 本周期刚恢复的通道集合
 */
bsw::Destinations GatewayPath::advance(Millis now, const bsw::RoutingPolicy &policy)
{
	bsw::Destinations restored{};
	if (offline) {
		for (std::size_t i = 0; i < buses.size(); ++i) {
			if (buses[i].advance(now)) {
				available[i] = !paused[i];
				restored[i] = true;
				--offline;
			}
		}
	}
	router.advance(now, policy, available);
	return restored;
}

/** @brief 按已选信号表解码，禁止混用合成车型的信号定义。
 * @param[in] frame 未改写的源帧
 * @param[in] now 单调时间，单位毫秒
 * @return 信号采集状态及样本
 */
Collection GatewayPath::collect(const bsw::Frame &frame, Millis now)
{
	if (auto &database = matrices[bsw::bus_index(frame.bus)]) {
		return database->receive(frame, now);
	}
	for (const auto &route : bsw::profile()) {
		if (frame.id != route.id || route.signal == Signal::none) {
			continue;
		}
		if (frame.length != route.length) {
			return {DecodeState::bad_length};
		}
		Collection result{DecodeState::collected};
		result.samples[0] = bsw::Com::unpack(route, frame);
		return result;
	}
	return {};
}

/** @brief 以同一份总线状态快照完成一次转发。
 * @param[in] frame 输入帧
 * @param[in] policy 当前电源及组控制
 * @param[in] now 单调时间，单位毫秒
 * @return 已记账的采集与发送结果
 */
RouteResult GatewayPath::receive(const bsw::Frame &frame, const bsw::RoutingPolicy &policy, Millis now)
{
	auto result = router.receive(frame, policy, available, now);
	if (result.state != RouteState::rejected && policy.awake && routes().collects(frame.bus) &&
	    result.state != RouteState::observed && (matrices[bsw::bus_index(frame.bus)] || frame.format == bsw::Format::classic) && router.awake(bsw::bus_index(frame.bus)) &&
	    available[bsw::bus_index(frame.bus)]) {
		result.acquisition = collect(frame, now);
		if (result.state == RouteState::unmatched && result.acquisition.state != DecodeState::ignored) {
			result.state = RouteState::observed;
		}
	}
	counters.observe(result);
	return result;
}

/** @brief 查询至少存在一条可用路径的功能组。
 * @param[in] policy 电源和组开关
 * @return 供状态查询使用的有效开关
 */
bsw::RoutingPolicy GatewayPath::effective(bsw::RoutingPolicy policy) const
{
	auto active = policy;
	active.enabled.fill(false);
	for (char bus : bsw::bus_names) {
		if (!routes().ingress(bus) || !online(bus)) {
			continue;
		}
		for (const auto &[id, rule] : routes().entries(bus)) {
			for (const auto target : rule.destinations()) {
				const auto i = bsw::bus_index(target);
				if (router.awake(i) && available[i] && policy.forwards(rule.group)) {
					active.enabled[static_cast<std::size_t>(rule.group)] = true;
				}
			}
		}
	}
	return active;
}
}
