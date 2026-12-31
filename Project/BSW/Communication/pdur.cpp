#include "BSW/Communication/pdur.hpp"
#include <algorithm>
#include <optional>
#include <type_traits>

namespace cp::bsw {
/** @brief 在启动或维护线程完成周期表和管理通道的索引。
 * @param[in] rules 校验完成的候选策略
 */
PduR::Prepared::Prepared(RouteTable rules)
	: table(std::move(rules)), limits(table.limit_count()), scheduled(table.period_count())
{
	for (char bus : bus_names) {
		if (table.channel(bus).nm.cycle) {
			managed[managed_count++] = bus;
		}
		for (const auto &entry : table.entries(bus)) {
			const auto &rule = entry.second;
			if (rule.period) {
				auto &sample = scheduled[rule.slot];
				sample.source = bus;
				sample.rule = &rule;
			}
		}
	}
}

/** @brief 交换整套策略和缓存，旧表随计划返回维护线程释放。
 * @param[in,out] plan 已准备的规则和槽位，交换后持有退役资源
 * @note 规则存放于标准分配器的 map 节点，移动后节点地址保持有效。
 */
void PduR::install(Prepared &&plan)
{
	static_assert(std::is_nothrow_swappable_v<RouteTable>);
	if (!table.compatible(plan.table)) {
		networks = {};
	}
	std::swap(table, plan.table);
	scheduled.swap(plan.scheduled);
	limits.swap(plan.limits);
	managed.swap(plan.managed);
	std::swap(managed_count, plan.managed_count);
	next_due = scheduled.empty() ? UINT64_MAX : 0;
	nm_due = managed_count ? 0 : UINT64_MAX;
}

/** @brief 撤销全部周期副本，保留限速时间。 */
void PduR::invalidate()
{
	next_due = UINT64_MAX;
	for (auto &timer : scheduled) {
		timer.cached = false;
	}
}

/** @brief 在控制器掉线事件到达时立即撤销受影响的缓存副本。
 * @param[in] bus 已声明的故障通道
 */
void PduR::isolate(char bus)
{
	if (!scheduled.empty()) {
		next_due = 0;
	}
	for (auto &timer : scheduled) {
		if (timer.source == bus) {
			timer.cached = false;
		}
		timer.eligible.at(bus_index(bus)) = false;
	}
}

/** @brief 仅在已配置管理报文的通道受理通信需求。
 * @param[in] bus 逻辑通道
 * @param[in] enabled 是否请求通信
 * @param[in] now 单调毫秒
 * @return 已处理时为真
 */
bool PduR::request(char bus, bool enabled, Millis now)
{
	if (!table.contains(bus) || !table.channel(bus).nm.cycle) {
		return false;
	}
	networks[bus_index(bus)].request(enabled, now);
	nm_due = 0;
	return true;
}

/** @brief 仅在首次可投递时生成目标载荷，同一规则的多个出口复用它。
 * @param[in] frame 未改写的输入
 * @param[in] rule 经校验的改写规则
 * @param[in,out] copy 尚未指定出口的输入副本
 */
static void transform(const Frame &frame, const Rule &rule, Frame &copy)
{
	copy.id = rule.target_id;
	copy.format = rule.output;
	const auto &bits = rule.bits;
	if (bits.width) {
		copy.length = bits.length;
		copy.data.fill(0);
		for (unsigned i = 0; i < bits.width; ++i) {
			const auto src = bits.start + i, dst = bits.offset + i;
			const auto bit = (frame.data[src / 8] >> (src % 8)) & 1U;
			copy.data[dst / 8] |= static_cast<std::uint8_t>(bit << (dst % 8));
		}
	}
}

/** @brief 在独立副本上改写标识符及授权位段，逐出口投递。
 * @param[in] frame 原始样本
 * @param[in] rule 精确匹配的规则
 * @param[in] available 控制器可用掩码
 * @return 逐出口发送结论
 */
RouteResult PduR::deliver(const Frame &frame, const Rule &rule, const Destinations &available) const
{
	RouteResult result;
	result.state = RouteState::blocked;
	std::optional<Frame> output;
	for (const auto bus : rule.destinations()) {
		const auto index = bus_index(bus);
		if (!available[index] || !awake(index)) {
			result.delivery[index] = Delivery::blocked;
			continue;
		}
		if (!output) {
			transform(frame, rule, output.emplace(frame));
		}
		output->bus = bus;
		if (interface.send(*output)) {
			result.delivery[index] = Delivery::sent;
			if (result.state != RouteState::failed) {
				result.state = RouteState::forwarded;
			}
		} else {
			result.delivery[index] = Delivery::failed;
			result.state = RouteState::failed;
		}
	}
	return result;
}

/** @brief 按源格式和白名单匹配，周期模式只缓存最新有效样本。
 * @param[in] frame 接收帧
 * @param[in] policy 当前组许可
 * @param[in] available 控制器状态
 * @param[in] now 单调毫秒
 * @return 本次输入引发的即时投递结论
 */
RouteResult PduR::receive(const Frame &frame, const RoutingPolicy &policy,
			  const Destinations &available, Millis now)
{
	RouteResult result;
	if (!CanIf::accepts(frame) || !table.ingress(frame.bus)) {
		return result;
	}
	const auto index = bus_index(frame.bus);
	const auto &port = table.channel(frame.bus);
	if (!port.fd && frame.format != Format::classic) {
		return result;
	}
	if (port.nm.cycle && frame.id == port.nm.id) {
		if (available[index] && policy.awake && networks[index].accept(frame, port.nm, now)) {
			nm_due = 0;
			result.state = RouteState::observed;
		}
		return result;
	}
	const auto *rule = table.lookup(frame.bus, frame.id);
	if (!rule) {
		result.state = RouteState::unmatched;
		return result;
	}
	if (frame.length != rule->length || frame.format != rule->input) {
		result.state = RouteState::bad_length;
		return result;
	}
	// 仅在整条规则被抑制时填充出口状态，正常投递由 deliver 一次记账。
	const auto blocked = [&] {
		result.state = RouteState::blocked;
		for (const auto bus : rule->destinations()) {
			result.delivery[bus_index(bus)] = Delivery::blocked;
		}
		return result;
	};
	if (!available[index] || !awake(index) || !policy.forwards(rule->group)) {
		if (rule->period) {
			scheduled[rule->slot].cached = false;
		}
		return blocked();
	}
	if (!rule->period && !rule->minimum) {
		return deliver(frame, *rule, available);
	}
	if (rule->period) {
		auto &timer = scheduled[rule->slot];
		if (!timer.cached) {
			next_due = 0;
		}
		timer.latest = frame;
		timer.updated = now;
		timer.cached = true;
		for (const auto bus : rule->destinations()) {
			const auto i = bus_index(bus);
			timer.eligible[i] = available[i] && awake(i);
		}
	}
	auto &timer = rule->period ? scheduled[rule->slot].rate : limits[rule->slot];
	if (timer.used && (now - timer.attempted < rule->minimum ||
	    (rule->period && now - scheduled[rule->slot].phase < rule->period))) {
		++limited;
		return blocked();
	}
	if (rule->period) {
		scheduled[rule->slot].phase = now;
		next_due = 0;
	}
	timer.used = true;
	timer.attempted = now;
	return deliver(frame, *rule, available);
}

/** @brief 只推进到期或有输入变化的网络，在关闭普通通信的边沿撤销样本。
 * @param[in] now 单调毫秒
 * @param[in] powered 整机通信许可
 * @param[in] available 控制器和端口共同许可
 */
void PduR::advance_networks(Millis now, bool powered, const Destinations &available)
{
	nm_due = UINT64_MAX;
	for (std::size_t j = 0; j < managed_count; ++j) {
		const auto bus = managed[j];
		const auto index = bus_index(bus);
		const bool was_awake = awake(index);
		const auto next = networks[index].advance(bus, table.channel(bus).nm, now, available[index] && powered, interface);
		nm_due = std::min(nm_due, next);
		if (was_awake && !awake(index)) {
			isolate(bus);
			if (sleep_sink) {
				sleep_sink(bus);
			}
		}
	}
}

/** @brief 跳过失约周期，原计划相位与实际尝试时间分别更新，TTL 优先。
 * @param[in,out] timer 单条周期规则的缓存
 * @param[in] now 单调毫秒
 * @param[in] policy 当前电源与功能组
 * @param[in] available 可用通道
 */
void PduR::advance_sample(Scheduled &timer, Millis now, const RoutingPolicy &policy, const Destinations &available)
{
	const auto index = bus_index(timer.source);
	const auto &rule = *timer.rule;
	bool remaining = false;
	for (const auto target : rule.destinations()) {
		const auto i = bus_index(target);
		timer.eligible[i] = timer.eligible[i] && available[i] && awake(i);
		remaining |= timer.eligible[i];
	}
	if (!remaining || !available[index] || !awake(index) || !policy.forwards(rule.group)) {
		timer.cached = false;
		return;
	}
	const auto age = now - timer.updated;
	const auto elapsed = now - timer.phase;
	if (age >= rule.lifetime) {
		const auto past = age - rule.lifetime;
		if (elapsed > past) {
			missed += (elapsed - past - 1) / rule.period;
		}
		timer.cached = false;
		++expired;
		return;
	}
	if (elapsed >= rule.period && now - timer.rate.attempted >= rule.minimum) {
		missed += elapsed / rule.period - 1;
		late_peak = std::max(late_peak, elapsed - rule.period);
		timer.phase = now - elapsed % rule.period;
		timer.rate.attempted = now;
		for (auto delivery : deliver(timer.latest, rule, timer.eligible).delivery) {
			periodic += delivery == Delivery::sent ? 1U : 0U;
			failures += delivery == Delivery::failed ? 1U : 0U;
		}
	}
	const auto phase_wait = rule.period - std::min(rule.period, now - timer.phase);
	const auto min_wait = rule.minimum - std::min(rule.minimum, now - timer.rate.attempted);
	const auto delay = std::min(std::max(phase_wait, min_wait), rule.lifetime - age);
	next_due = std::min(next_due, now + std::min(delay, UINT64_MAX - now));
}

/** @brief 先处理通信状态边沿，仅在许可变化、换表或到期时扫描周期样本。
 * @param[in] now 单调毫秒
 * @param[in] policy 当前电源与功能组
 * @param[in] available 控制器和端口共同许可
 */
void PduR::advance(Millis now, const RoutingPolicy &policy, const Destinations &available)
{
	// 即时转发和最小间隔都在接收时判定。安装新表时会重新初始化到期时间。
	if (!managed_count && scheduled.empty()) {
		return;
	}
	const bool changed = last_available != available || last_policy.awake != policy.awake;
	const bool groups = last_policy.enabled != policy.enabled;
	last_available = available;
	last_policy = policy;
	if (managed_count && (changed || now >= nm_due)) {
		advance_networks(now, policy.awake, available);
	}
	if (scheduled.empty() || (!changed && !groups && now < next_due)) {
		return;
	}
	++scans;
	next_due = UINT64_MAX;
	for (auto &timer : scheduled) {
		if (timer.cached) {
			advance_sample(timer, now, policy, available);
		}
	}
}

/** @brief 独立统计调度发送，避免污染输入帧守恒关系。
 * @return 版本、周期统计及已启用的网络管理状态
 */
std::string PduR::status() const
{
	auto row = "NETWORK version=" + std::to_string(table.version()) + " limited=" + std::to_string(limited) +
		" expired=" + std::to_string(expired) + " periodic=" + std::to_string(periodic) +
		" failed=" + std::to_string(failures);
	for (char bus : bus_names) {
		if (table.channel(bus).nm.cycle) {
			row += std::string(" ") + bus + "=" + networks[bus_index(bus)].status();
		}
	}
	return row + " limit_slots=" + std::to_string(limits.size()) +
		" periodic_slots=" + std::to_string(scheduled.size()) + " missed=" + std::to_string(missed) +
		" late_peak_ms=" + std::to_string(late_peak) + " scans=" + std::to_string(scans);
}
}
