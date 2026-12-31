#include "Platform/Linux/os/reactor.hpp"
#include "Platform/Linux/os/thread.hpp"
#include "Platform/Linux/os/route_alarm.hpp"
#include "RTE/runtime.hpp"
#include "Platform/Linux/modem/manager.hpp"
#include "Platform/Linux/ble/bluez.hpp"
#include "Platform/Linux/recorder/recorder.hpp"
#include "Platform/Linux/ethernet/server.hpp"
#include "Platform/Linux/os/fd.hpp"
#include "Platform/Linux/can/endpoint.hpp"
#include "Platform/Linux/ipc/control.hpp"
#include "Platform/Linux/os/settings.hpp"
#include "Platform/Linux/os/supervision.hpp"
#include "Platform/Linux/os/fault_log.hpp"
#include "Platform/Linux/communication/client.hpp"
#include "Platform/Linux/storage/writer.hpp"
#include "Platform/Linux/storage/route_store.hpp"
#include <algorithm>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <mutex>
#include <thread>
#include <system_error>
#include <csignal>
#include <iostream>
#include <stdexcept>
#include <sys/epoll.h>
#include <sys/signalfd.h>
#include <sys/timerfd.h>
#include <unistd.h>
#include <utility>

namespace cp::host {
/** @brief 先屏蔽信号再启动其他线程，避免在异步处理器内访问业务对象。
 * @param[in] reload 是否接收凭据重载信号
 * @return 绑定了进程信号掩码的非阻塞描述符
 */
static Fd signal_source(bool reload)
{
	sigset_t mask;
	sigemptyset(&mask);
	sigaddset(&mask, SIGINT);
	sigaddset(&mask, SIGTERM);
	if (reload) {
		sigaddset(&mask, SIGHUP);
	}
	check(sigprocmask(SIG_BLOCK, &mask, nullptr));
	return Fd(signalfd(-1, &mask, SFD_CLOEXEC | SFD_NONBLOCK));
}

/** @brief 消费一次控制信号，换证请求只投递给会话线程。
 * @param[in] fd 信号描述符
 * @param[in,out] communication 当前启用的传输服务
 * @param[in,out] log 可选审计队列
 * @param[in] now 当前单调毫秒
 * @return 本次要求停止接收时返回真
 */
static bool stopping(int fd, std::optional<SessionClient> &communication, std::optional<FaultLog> &log, Millis now)
{
	signalfd_siginfo info{};
	const auto bytes = read(fd, &info, sizeof(info));
	if (bytes < 0 && (errno == EAGAIN || errno == EINTR)) {
		return false;
	}
	if (bytes != sizeof(info)) {
		throw std::runtime_error("signal read failed");
	}
	if (info.ssi_signo == SIGHUP && communication) {
		const bool accepted = communication->reload();
		if (log) {
			log->audit(now, AuditAction::certificate_request, accepted);
		}
		return false;
	}
	return true;
}

/** @brief 停机时只允许在剩余预算内排空，避免永久等待故障介质。
 * @param[in] budget 接收停止信号后留给全部后台任务的总时长
 * @return 在所有工作线程之后析构并取消的进程级看护线程
 * @note 超时以 124 退出，禁止分离仍引用存储对象的线程或伪造成功确认。
 */
static std::jthread stop_guard(std::chrono::milliseconds budget)
{
	const auto deadline = std::chrono::steady_clock::now() + budget;
	try {
		return std::jthread([deadline](std::stop_token stop) {
			name_thread("sh-stop");
			std::mutex mutex;
			std::condition_variable_any wake;
			std::unique_lock lock(mutex);
			wake.wait_until(lock, stop, deadline, [] { return false; });
			if (!stop.stop_requested()) {
				std::_Exit(124);
			}
		});
	} catch (const std::system_error &) {
		// 无法启动看护线程时同样走崩溃恢复路径。
		std::_Exit(124);
	}
}

namespace {
/** @brief 单写者的提交与监督阶段。所有引用均由 serve 栈帧持有。 */
struct Cycle {
	using Clock = std::chrono::steady_clock;
	Runtime &rt;
	Control &control;
	CheckpointWriter &writer;
	Supervisor &supervisor;
	std::optional<SessionClient> &communication;
	std::optional<FaultLog> &log;
	std::optional<CanEndpoint> &can;
	Clock::time_point last;
	void finish(int fd, std::optional<bool> reply, bool periodic);
	void monitor(bool healthy);
};

/** @brief 将模块退化边沿交给日志队列，健康周期完成后才通知外部监督器。
 * @param[in] healthy 本轮调度是否符合预算
 */
void Cycle::monitor(bool healthy)
{
	if (log) {
		const auto now = rt.time_ms();
		const auto paused = can ? can->paused_count() : 0U;
		log->observe(now, LogModule::can, paused != 0, paused);
		log->observe(now, LogModule::storage, !writer.healthy(), writer.committed());
		log->observe(now, LogModule::scheduler, !healthy, supervisor.missed());
		if (communication) {
			log->observe(now, LogModule::communication, communication->retrying(now), communication->failure_count());
		}
	}
	supervisor.complete(healthy && writer.healthy());
}

/** @brief 先更新监督故障，再提交快照，按已持久化代号释放通信和控制回复。
 * @param[in] fd 本轮就绪描述符
 * @param[in] reply 本地应答，空表示无需应答
 * @param[in] periodic 是否消费了监督节拍
 */
void Cycle::finish(int fd, std::optional<bool> reply, bool periodic)
{
	bool healthy = false;
	if (periodic) {
		const auto completed = Clock::now();
		const auto gap = std::chrono::duration_cast<std::chrono::milliseconds>(completed - last);
		healthy = rt.checkpoint(static_cast<Millis>(gap.count()));
		last = completed;
	}
	const auto ticket = writer.submit(fd);
	if (communication) {
		communication->flush(rt, ticket, writer.committed());
	}
	control.flush(reply, ticket, writer.committed());
	if (periodic) {
		monitor(healthy);
	}
}

/** @brief 只为实际读取的节拍结算监督，允许过期就绪通知。
 * @param[in] fd timerfd 描述符
 * @param[in,out] supervisor 监督采样器
 * @return 读取完整计数时为真
 */
bool sample_timer(int fd, Supervisor &supervisor)
{
	std::uint64_t ticks = 0;
	const auto bytes = read(fd, &ticks, sizeof(ticks));
	if (bytes == sizeof(ticks)) {
		supervisor.sample(ticks);
		return true;
	}
	if (bytes >= 0 || (errno != EAGAIN && errno != EINTR)) {
		throw std::runtime_error("timer read failed");
	}
	return false;
}
}

/** @brief 单写者事件循环，受限帧批次和单次控制事件共用提交边界。
 * @param[in,out] rt 产品运行时
 * @param[in,out] storage 在所有线程退出后才销毁的存储后端
 * @param[in] settings 启动时校验的只读配置
 * @param[in] conflict 系统装配时提供的密钥隔离检查
 * @param[in] drivers 由系统装配的可选帧驱动
 * @return 正常停机并排空已接受状态后返回零
 * @throws std::exception 关键描述符或持久化失败时交由进程边界处理
 */
int serve(Runtime &rt, bsw::CheckpointPort &storage, const Settings &settings,
	  KeyConflict conflict, FrameDrivers drivers)
{
	auto signals = signal_source(settings.communication.has_value());
	name_thread("sh-reactor");
	Fd ep(epoll_create1(EPOLL_CLOEXEC));
	Fd clock(timerfd_create(CLOCK_MONOTONIC, TFD_CLOEXEC | TFD_NONBLOCK));
	watch(ep.get(), clock.get());
	watch(ep.get(), signals.get());
	std::jthread guard;
	Supervisor supervisor;
	CheckpointWriter writer(ep.get(), storage);
	using Clock = std::chrono::steady_clock;
	std::int64_t event_peak = 0, advance_peak = 0, post_peak = 0;
	std::optional<FaultLog> log;
	auto recorder = Recorder::attach(rt, settings);
	struct Disconnect {
		Runtime &runtime;
		~Disconnect()
		{
			runtime.connect_log({});
			runtime.connect_recorder({}, {}, {});
		}
	} disconnect{rt};
	if (!conflict) {
		throw std::invalid_argument("missing key isolation policy");
	}
	EthernetServer ethernet(settings.ethernet, std::move(conflict), ep.get());
#if NCU_WITH_BLE
	std::optional<Bluez> ble;
	if (settings.battery_sensor) {
		ble.emplace(*settings.ble_path);
	}
#endif
	std::optional<Manager> modem;
	if (settings.modem) {
		modem.emplace(*settings.modem);
	}
	std::optional<SessionClient> communication;
	if (settings.communication) {
		rt.enable_transport(settings.communication->driver.network, settings.commands);
		communication.emplace(*settings.communication);
	}
	if (settings.log_dir) {
		log.emplace(settings.log_dir->c_str());
		rt.connect_log([&](Millis ms, Fault fault, bool active) { log->post(ms, fault, active); });
	}
	std::optional<CanEndpoint> can;
	if (settings.with_bus) {
		can.emplace(ep.get(), rt, settings.isotp, drivers);
	}
	Control control(ep.get(), settings, rt, ethernet, communication ? &*communication : nullptr,
			supervisor, log ? &*log : nullptr, [&] {
		return "METRICS event_peak_us=" + std::to_string(event_peak) +
			(can ? can->metrics() : " forward_peak_us=0 forwarded_copies=0 kernel_lost=0") + writer.status() +
			" log_peak=" + std::to_string(log ? log->peak() : 0) +
			" log_limited=" + std::to_string(log ? log->limited() : 0) +
			" dispatches=" + std::to_string(rt.runs()) + " coalesced=" + std::to_string(rt.skipped()) +
			" routing_only=" + std::to_string(rt.fast_runs()) +
			" advance_peak_us=" + std::to_string(advance_peak) + " post_peak_us=" + std::to_string(post_peak);
	});
	if (settings.route_store && (rt.routes().version() || settings.route_state)) {
		settings.route_store->activate();
	}
	supervisor.configure(settings, clock.get());
	const auto start = Clock::now();
	RouteAlarm route_alarm(ep.get(), start);
	route_alarm.arm(rt.route_deadline());
	Cycle cycle{rt, control, writer, supervisor, communication, log, can, start};
	supervisor.ready();
	std::cout << (settings.backend == Backend::vcan ? "VCAN READY" : "SERVICE READY") << std::endl;
	std::array<epoll_event, 8> ready{};
	for (;;) {
		int count = epoll_wait(ep.get(), ready.data(), static_cast<int>(ready.size()), -1);
		if (count < 0 && errno == EINTR) {
			continue;
		}
		check(count);
		for (int i = 0; i < count; ++i) {
			int fd = ready[static_cast<std::size_t>(i)].data.fd;
			const auto entered = Clock::now();
			rt.advance(route_alarm.elapsed(entered));
			const auto advanced = Clock::now();
			if (can) {
				can->tick();
			}
			if (log) {
				rt.log_overflow(log->lost());
			}
			std::optional<bool> reply;
			bool periodic = false;
			auto scope = RunScope::product;
			if (fd == signals.get()) {
				if (stopping(fd, communication, log, rt.time_ms())) {
					guard = stop_guard(settings.stop_budget);
					supervisor.stopping();
					writer.finish();
					if (recorder) {
						recorder->finish();
						std::cout << recorder->status() << std::endl;
					}
					std::cout << rt.status() << std::endl;
					return 0;
				}
			} else if (fd == clock.get()) {
				periodic = sample_timer(fd, supervisor);
				if (periodic) {
					reply = control.complete();
				}
			} else if (route_alarm.consume(fd)) {
				scope = RunScope::routing;
			} else {
				const auto work = can ? can->handle(fd, route_alarm.boundary(rt.time_ms())) : std::optional<RunScope>{};
				if (work) {
					scope = *work;
				} else {
					reply = control.receive(fd);
				}
			}
#if NCU_WITH_BLE
			if (ble) {
				ble->update(rt);
				scope = RunScope::product;
			}
#endif
			if (modem) {
				modem->update(rt);
				scope = RunScope::product;
			}
			if (communication) {
				communication->update(rt);
				scope = RunScope::product;
			}
			rt.dispatch(scope);
			route_alarm.arm(rt.route_deadline());
			ethernet.cycle(rt, fd);
			cycle.finish(fd, reply, periodic);
			const auto done = Clock::now();
			using Micros = std::chrono::microseconds;
			const auto measure = [](Clock::duration interval) {
				return std::chrono::duration_cast<Micros>(interval).count();
			};
			advance_peak = std::max<std::int64_t>(advance_peak, measure(advanced - entered));
			post_peak = std::max<std::int64_t>(post_peak, measure(done - advanced));
			event_peak = std::max<std::int64_t>(event_peak, measure(done - entered));
		}
	}
}
}
