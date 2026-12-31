#include "Platform/Linux/can/endpoint.hpp"
#include "Platform/Linux/can/cantp.hpp"
#include "RTE/runtime.hpp"
#include <algorithm>
#include <linux/can.h>
#include <linux/can/isotp.h>
#include <sys/socket.h>

namespace cp::host {
/** @brief 先验证 RAW 接口，再装配诊断套接字与发送回调。
 * @param[in] ep 事件集合
 * @param[in,out] runtime 由调度线程独占的运行时
 * @param[in] drivers 可选的平台扩展工厂
 * @param[in] diagnostics 是否启用内核 ISO-TP
 */
CanEndpoint::CanEndpoint(int ep, Runtime &runtime, bool diagnostics, FrameDrivers drivers)
	: rt(runtime), poller(ep), local_enabled(diagnostics), ports(ep, runtime.routes(), diagnostics, drivers)
{
	for (const auto &link : rt.routes().diagnostics()) {
		if (!link.additional) {
			relays.at(relay_count++).emplace(ep, ports.interface_index(link.bus), link, rt.routes().diagnostics());
		}
	}
	if (diagnostics) {
		open_tp();
	}
	ports.on_state([this](char bus, PortState state) { rt.port_state(bus, state); });
	rt.set_transmitter([this](const bsw::Frame &frame) {
		const bool sent = ports.send(frame);
		if (sent && received != Clock::time_point{}) {
			const auto elapsed = std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - received);
			peak = std::max<std::int64_t>(peak, elapsed.count());
			++samples;
		}
		return sent;
	});
}

/** @brief 在端口销毁前撤销运行时持有的回调。 */
CanEndpoint::~CanEndpoint()
{
	rt.set_transmitter({});
}

/** @brief 本地诊断与帧端口使用相同的已验证接口。 */
void CanEndpoint::open_tp()
{
	const auto &link = rt.routes().isotp();
	tp.emplace(socket(AF_CAN, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, CAN_ISOTP));
	bind_isotp(tp->get(), ports.interface_index(link.bus), link);
	watch(poller, tp->get());
}

/** @brief 空闲时也检查诊断请求和连接是否过期。 */
void CanEndpoint::tick()
{
	const auto changed = ports.tick(rt.time_ms());
	if (local_enabled) {
		const auto bus = rt.routes().isotp().bus;
		if (bus == changed || ports.paused(bus)) {
			tp.reset();
			rt.reset_bus_diagnostic();
		}
		if (!tp && !ports.paused(bus) && rt.time_ms() >= retry_tp) {
			try {
				open_tp();
			} catch (const std::exception &) {
				tp.reset();
				rt.tp_error();
				retry_tp = rt.time_ms() + 1000;
			}
		}
	}
	for (std::size_t i = 0; i < relay_count; ++i) {
		auto &relay = *relays[i];
		if (changed == relay.bus()) {
			relay.rebind(ports.interface_index(changed));
		}
		relay.tick(rt.time_ms(), !ports.paused(relay.bus()) && rt.permits_diagnostics(relay.bus()));
	}
}

/** @brief 区分诊断、控制器状态和普通 CAN 帧。
 * @param[in] fd 当前就绪描述符
 * @param[in] boundary 下一毫秒的单调时间边界
 * @return 属于本端点时返回所需调度范围，否则为空
 */
std::optional<RunScope> CanEndpoint::handle(int fd, Clock::time_point boundary)
{
	for (std::size_t i = 0; i < relay_count; ++i) {
		auto &relay = *relays[i];
		if (relay.handle(fd, rt.time_ms(), !ports.paused(relay.bus()) && rt.permits_diagnostics(relay.bus()))) {
			return RunScope::product;
		}
	}
	if (tp && fd == tp->get()) {
		if (!dispatch_isotp(fd, rt)) {
			rt.tp_error();
		}
		return RunScope::product;
	}
	const char bus = ports.channel(fd);
	if (!bus) {
		return {};
	}
	auto scope = RunScope::routing;
	ports.drain(bus, boundary, [&](const FrameInput &input) {
		if (const auto *event = std::get_if<bsw::BusEvent>(&input)) {
			rt.bus_event(bus, *event);
			scope = RunScope::product;
			return false;
		}
		received = Clock::now();
		scope = rt.can(std::get<bsw::Frame>(input));
		received = {};
		return scope == RunScope::routing && rt.route_deadline() > rt.time_ms();
	});
	return scope;
}

/** @brief 查询用户态转发窗口与内核接收丢失。
 * @return 成功发送副本数、峰值微秒和溢出累计
 */
std::string CanEndpoint::metrics() const
{
	std::string details;
	if (relay_count) {
		std::uint64_t timeouts = 0, rejected = 0;
		for (std::size_t i = 0; i < relay_count; ++i) {
			timeouts += relays[i]->timeout_count();
			rejected += relays[i]->rejection_count();
			details += relays[i]->metrics();
		}
		details += " diag_timeouts=" + std::to_string(timeouts) + " diag_rejected=" + std::to_string(rejected);
	}
	return " forward_peak_us=" + std::to_string(peak) + " forwarded_copies=" + std::to_string(samples) +
		" kernel_lost=" + std::to_string(ports.dropped()) + ports.metrics() + details;
}
}
