#include "Platform/Linux/can/standalone.hpp"
#include "Platform/Linux/os/thread.hpp"
#include "Platform/Linux/os/route_alarm.hpp"
#include "Platform/Linux/os/fd.hpp"
#include "Platform/Linux/can/text.hpp"
#include "RTE/gateway.hpp"
#include <cerrno>
#include <charconv>
#include <chrono>
#include <csignal>
#include <iostream>
#include <limits>
#include <sstream>
#include <sys/epoll.h>
#include <sys/signalfd.h>
#include <sys/timerfd.h>
#include <unistd.h>

namespace cp::host {
/** @brief 输出可用于核对帧数守恒的最小统计。
 * @param[in] stats 当前累计统计
 */
static void print_stats(const asw::Gateway &stats)
{
	std::cout << "STATUS rx=" << stats.rx << " rejected=" << stats.rejected << " unmatched=" << stats.unmatched
		  << " observed=" << stats.observed << " bad_length=" << stats.bad_length << " tx=" << stats.tx
		  << " tx_fail=" << stats.failed << " blocked=" << stats.blocked << " collected=" << stats.collected
		  << " decode_errors=" << stats.decode_errors << '\n';
}

/** @brief 处理一条最小台架输入，未授权的帧仍由网关计入过滤统计。
 * @param[in,out] gateway 网关路径
 * @param[in,out] now 虚拟单调时间，单位毫秒
 * @param[in] line 长度不超过 159 字节的输入行
 * @return 接受输入时返回真
 */
static bool execute(GatewayPath &gateway, Millis &now, const char *line)
{
	std::istringstream row(line);
	std::string op, arg, value, extra;
	if (!(row >> op)) {
		return true;
	}
	if (op == "NETWORK" && !(row >> extra)) {
		std::cout << gateway.network_status() << '\n';
		return true;
	}
	if (op == "STATUS" && !(row >> extra)) {
		print_stats(gateway.stats());
		return true;
	}
	if (!(row >> arg)) {
		return false;
	}
	if (op == "SIGNAL" && !(row >> extra)) {
		const auto result = gateway.signal_value(arg, now);
		if (!result.empty()) {
			std::cout << result << '\n';
			return true;
		}
		return false;
	}
	if (op == "TICK" && !(row >> extra)) {
		Millis step = 0;
		const auto end = arg.data() + arg.size();
		const auto parsed = std::from_chars(arg.data(), end, step);
		if (parsed.ec != std::errc{} || parsed.ptr != end || step > max_time_ms - now) {
			return false;
		}
		now += step;
		gateway.advance(now);
		return true;
	}
	if (arg.size() != 1 || !gateway.routes().contains(arg.front()) || !(row >> value) || row >> extra) {
		return false;
	}
	if (op == "NM" && (value == "REQUEST" || value == "RELEASE")) {
		return gateway.request(arg.front(), value == "REQUEST", now);
	}
	if (op == "BUS" && (value == "OFF" || value == "RESTARTED")) {
		gateway.signal(arg.front(), value == "OFF" ? bsw::BusEvent::off : bsw::BusEvent::restarted, now);
		return true;
	}
	const auto input = parse_frame(arg.front(), value);
	if (op != "CAN" || !input) {
		return false;
	}
	gateway.receive(*input, {}, now);
	return true;
}

/** @brief 使用固定行缓冲区回放，超长行整体丢弃。
 * @param[in,out] gateway 已配置的网关路径
 * @return 正常为零，读写异常为一，输入错误为二
 */
int replay_gateway(GatewayPath &gateway)
{
	gateway.set_transmitter([](const bsw::Frame &frame) {
		std::cout << render(frame) << '\n';
		return bool(std::cout);
	});
	Millis now = 0;
	int result = 0;
	char line[160];
	while (!std::cin.eof()) {
		if (std::cin.getline(line, sizeof(line))) {
			const auto count = std::cin.gcount() - (std::cin.eof() ? 0 : 1);
			if (count != static_cast<std::streamsize>(std::string_view(line).size()) || !execute(gateway, now, line)) {
				result = 2;
			}
		} else if (std::cin.bad()) {
			return 1;
		} else if (!std::cin.eof()) {
			std::cin.clear();
			std::cin.ignore(std::numeric_limits<std::streamsize>::max(), '\n');
			result = 2;
		}
		if (!std::cout.flush()) {
			return 1;
		}
	}
	return result;
}

/** @brief 最小台架用定时器推进网络状态和报文周期，终止信号触发退出。
 * @param[in,out] gateway 已完成配置的网关
 * @param[in] drivers 启动时注入的驱动集合
 * @return 收到终止信号并正常释放描述符时返回零
 */
int serve_gateway(GatewayPath &gateway, FrameDrivers drivers)
{
	name_thread("sh-gateway");
	sigset_t mask;
	sigemptyset(&mask);
	sigaddset(&mask, SIGINT);
	sigaddset(&mask, SIGTERM);
	check(sigprocmask(SIG_BLOCK, &mask, nullptr));
	Fd ep(epoll_create1(EPOLL_CLOEXEC));
	Fd stop(signalfd(-1, &mask, SFD_CLOEXEC | SFD_NONBLOCK));
	watch(ep.get(), stop.get());
	Fd timer(timerfd_create(CLOCK_MONOTONIC, TFD_CLOEXEC | TFD_NONBLOCK));
	const itimerspec interval{{0, 10000000}, {0, 10000000}};
	check(timerfd_settime(timer.get(), 0, &interval, nullptr));
	watch(ep.get(), timer.get());
	FramePorts ports(ep.get(), gateway.routes(), false, drivers);
	struct Detach {
		GatewayPath &path;
		~Detach()
		{
			path.set_transmitter({});
		}
	} detach{gateway};
	ports.on_state([&gateway](char bus, PortState state) { gateway.port_state(bus, state); });
	gateway.set_transmitter([&](const bsw::Frame &frame) { return ports.send(frame); });
	const auto start = std::chrono::steady_clock::now();
	RouteAlarm route_alarm(ep.get(), start);
	route_alarm.arm(gateway.deadline());
	std::cout << "VCAN READY" << std::endl;
	for (;;) {
		epoll_event ready{};
		const int count = epoll_wait(ep.get(), &ready, 1, -1);
		if (count < 0 && errno == EINTR) {
			continue;
		}
		check(count);
		if (ready.data.fd == stop.get()) {
			print_stats(gateway.stats());
			std::cout << gateway.network_status() << '\n' << "METRICS kernel_lost=" << ports.dropped()
				  << ports.metrics() << '\n';
			return 0;
		}
		const char bus = ports.channel(ready.data.fd);
		const auto now = route_alarm.elapsed(std::chrono::steady_clock::now());
		ports.tick(now);
		const bool route_tick = route_alarm.consume(ready.data.fd);
		gateway.advance(now);
		route_alarm.arm(gateway.deadline());
		if (route_tick) {
			continue;
		}
		if (ready.data.fd == timer.get()) {
			std::uint64_t ticks = 0;
			const auto bytes = read(timer.get(), &ticks, sizeof(ticks));
			if (bytes != sizeof(ticks) && (bytes >= 0 || (errno != EINTR && errno != EAGAIN))) {
				return 1;
			}
			continue;
		}
		if (!bus) {
			continue;
		}
		ports.drain(bus, route_alarm.boundary(now), [&](const FrameInput &input) {
			if (const auto *event = std::get_if<bsw::BusEvent>(&input)) {
				gateway.signal(bus, *event, now);
				return false;
			}
			gateway.receive(std::get<bsw::Frame>(input), {}, now);
			return gateway.deadline() > now;
		});
		if (gateway.deadline() == 0) {
			gateway.advance(now);
		}
		route_alarm.arm(gateway.deadline());
	}
}
}
