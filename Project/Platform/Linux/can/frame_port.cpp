#include "Platform/Linux/can/frame_port.hpp"
#include "Platform/Linux/can/socketcan.hpp"
#include "Platform/Linux/os/fd.hpp"
#include "BSW/Communication/canif.hpp"
#include "Platform/Linux/os/bounded_queue.hpp"
#include "Platform/Linux/os/thread.hpp"
#include <thread>
#include <algorithm>
#include <cerrno>
#include <ctime>
#include <fcntl.h>
#include <sys/epoll.h>
#include <map>
#include <stdexcept>

namespace cp::host {
/** @brief 将驱动系统错误映射到通用端口结果。
 * @param[in] error 失败调用保存的 errno
 * @return 资源繁忙、超时、离线或其他 I/O 故障
 */
PortResult port_error(int error)
{
	if (error == EAGAIN || error == EINTR || error == ENOBUFS) {
		return PortResult::busy;
	}
	if (error == ENETDOWN || error == ENODEV || error == ENXIO || error == ENETUNREACH) {
		return PortResult::offline;
	}
	return error == ETIMEDOUT ? PortResult::timeout : PortResult::io;
}

/** @brief 只读接线在启动时复制，每个通道最多一个未消费任务。 */
struct FramePorts::Recovery {
	struct Binding {
		std::string device;
		bsw::Channel config;
		bool ingress = false;
		decltype(FrameDriver::open) open = nullptr;
	};
	struct Result {
		char bus;
		std::unique_ptr<FramePort> port;
	};
	std::array<Binding, bus_limit> bindings{};
	BoundedQueue<char, bus_limit> jobs;
	BoundedQueue<Result, bus_limit> results;
	std::jthread worker;
	~Recovery()
	{
		jobs.close();
	}
	void run();
};

/** @brief 后台查询设备并尝试打开，失败后由事件线程安排下一次退避。 */
void FramePorts::Recovery::run()
{
	name_thread("sh-can-reopen");
	while (const auto bus = jobs.pop()) {
		const auto &binding = bindings[bsw::bus_index(*bus)];
		Result result{*bus, nullptr};
		try {
			result.port = binding.open({*bus, binding.device, binding.config, binding.ingress});
		} catch (const std::exception &) {
			// 接口尚未出现或权限改变，空结果保持隔离。
		}
		results.push(std::move(result));
	}
}

/** @brief 在线程依赖的接线和队列销毁前结束重建工作。 */
FramePorts::~FramePorts() = default;

/** @brief 先检查工厂与全部绑定，再逐个打开端口。失败时由成员析构回收。
 * @param[in] ep 事件线程持有的 epoll 描述符
 * @param[in] table 已校验的策略
 * @param[in] isotp 是否启用本地诊断服务
 * @param[in] drivers 来自受信装配代码的附加工厂
 */
FramePorts::FramePorts(int ep, const bsw::RouteTable &table, bool isotp, FrameDrivers drivers)
	: poller(ep), remote(table.diagnostics())
{
	if (isotp) {
		if (!table.allows_isotp()) {
			throw std::invalid_argument("invalid ISO-TP binding");
		}
		local = table.isotp();
	}
	std::map<std::string_view, FrameDriver> factories{
		{"socketcan", {"socketcan", open_socketcan, true}}, {"udp", {"udp", open_udp}}
	};
	for (const auto &driver : drivers) {
		if (driver.name.empty() || !driver.open || !factories.emplace(driver.name, driver).second) {
			throw std::invalid_argument("invalid or duplicate frame driver");
		}
	}
	for (char bus : bsw::bus_names) {
		if (table.contains(bus) && !factories.contains(table.channel(bus).driver)) {
			throw std::invalid_argument("unknown frame driver");
		}
	}
	for (char bus : bsw::bus_names) {
		if (!table.contains(bus)) {
			continue;
		}
		const auto &config = table.channel(bus);
		auto &slot = slots[bsw::bus_index(bus)];
		slot.bus = bus;
		slot.listen = config.listen;
		slot.fd = config.fd;
		const auto &driver = factories.at(config.driver);
		slot.can_rebuild = driver.rebuild;
		if (driver.rebuild) {
			if (!recovery) {
				recovery = std::make_unique<Recovery>();
			}
			recovery->bindings[bsw::bus_index(bus)] = {table.device(bus), config, table.ingress(bus), driver.open};
		}
		slot.port = driver.open({bus, table.device(bus), config, table.ingress(bus)});
		if (!slot.port || slot.port->descriptor() < 0) {
			throw std::runtime_error("invalid frame port");
		}
		attach(slot, *slot.port);
	}
	if (recovery) {
		recovery->worker = std::jthread([task = recovery.get()] { task->run(); });
	}
}

/** @brief 启动与设备恢复共用同一套能力和描述符校验。
 * @param[in] slot 目标接口的许可
 * @param[in] port 工厂返回的候选端口
 */
void FramePorts::attach(const Slot &slot, const FramePort &port) const
{
	const auto caps = port.capabilities();
	const int fd = port.descriptor();
	const int flags = fcntl(fd, F_GETFL);
	const int descriptor_flags = fcntl(fd, F_GETFD);
	if (flags < 0 || !(flags & O_NONBLOCK) || descriptor_flags < 0 || !(descriptor_flags & FD_CLOEXEC) ||
	    (!slot.listen && !caps.transmit) || (slot.fd && !caps.fd)) {
		throw std::invalid_argument("incompatible frame port");
	}
	watch(poller, fd);
}

/** @brief 由单调时间设置下次探测，持续故障最多等待五秒。
 * @param[in,out] slot 故障端口
 */
void FramePorts::backoff(Slot &slot)
{
	slot.retry = now + slot.delay;
	slot.delay = std::min<Millis>(slot.delay * 2, 5000);
}

/** @brief 在事件线程交付端口边沿，收发失败共用同一隔离状态。
 * @param[in,out] slot 已绑定的驱动实例
 * @param[in] state 完成描述符操作后的真实状态
 */
void FramePorts::transition(Slot &slot, PortState state)
{
	const bool down = state == PortState::paused;
	if (slot.suspended == down) {
		return;
	}
	slot.suspended = down;
	slot.probing = !down;
	if (down) {
		++suspended;
		backoff(slot);
	} else {
		--suspended;
	}
	if (state_sink) {
		state_sink(slot.bus, state);
	}
}

/** @brief 重挂后首次成功收发才复位退避，纯发送设备也能完成探测。
 * @param[in,out] slot 操作成功的端口
 */
void FramePorts::confirm(Slot &slot)
{
	if (slot.probing) {
		slot.probing = false;
		slot.delay = 100;
		++slot.recoveries;
	}
}

/** @brief 暂停故障入口，避免水平触发错误占满事件线程。设备离线才重建，禁止重放。
 * @param[in,out] slot 对应通道状态
 * @param[in] result 驱动本次结果
 */
void FramePorts::account(Slot &slot, PortResult result)
{
	if (result == PortResult::busy) {
		++slot.busy;
	} else if (result == PortResult::invalid) {
		++slot.malformed;
	} else if (result == PortResult::timeout || result == PortResult::offline || result == PortResult::io) {
		++slot.faults;
		slot.timeouts += result == PortResult::timeout;
		slot.offline += result == PortResult::offline;
		slot.replace = result == PortResult::offline && slot.can_rebuild;
		check(epoll_ctl(poller, EPOLL_CTL_DEL, slot.port->descriptor(), nullptr));
		transition(slot, PortState::paused);
	}
}

/** @brief 为诊断通道提供实际绑定的接口编号。
 * @param[in] bus 已声明总线
 * @return 内核分配的接口编号
 */
int FramePorts::interface_index(char bus) const
{
	return slots.at(bsw::bus_index(bus)).port->capabilities().interface_index;
}

/** @brief 每轮最多接管一个新端口，普通超时只恢复原描述符。
 * @param[in] time 当前单调毫秒
 * @return 已替换的通道，零表示无设备替换
 */
char FramePorts::tick(Millis time)
{
	now = time;
	if (!suspended) {
		return 0;
	}
	char changed = 0;
	if (recovery) {
		if (auto result = recovery->results.try_pop()) {
			auto &slot = slots[bsw::bus_index(result->bus)];
			slot.rebuilding = false;
			if (result->port) {
				try {
					attach(slot, *result->port);
				} catch (const std::exception &) {
					result->port.reset();
				}
			}
			if (result->port) {
				const auto stats = slot.port->counters();
				slot.previous_drops += stats.dropped;
				slot.previous_busy += stats.busy_ns.value_or(0);
				slot.port = std::move(result->port);
				++slot.reopens;
				slot.replace = false;
				transition(slot, PortState::available);
				changed = result->bus;
			} else {
				++slot.reopen_errors;
				backoff(slot);
			}
		}
	}
	for (const char bus : bsw::bus_names) {
		auto &slot = slots[bsw::bus_index(bus)];
		if (!slot.suspended || slot.rebuilding || now < slot.retry) {
			continue;
		}
		if (slot.replace) {
			slot.rebuilding = recovery->jobs.push(bus);
			if (!slot.rebuilding) {
				backoff(slot);
			}
			continue;
		}
		watch(poller, slot.port->descriptor());
		transition(slot, PortState::available);
	}
	return changed;
}

/** @brief 将就绪描述符还原为可信的逻辑通道。
 * @param[in] fd 事件描述符
 * @return 非帧端口返回零
 */
char FramePorts::channel(int fd) const
{
	for (char bus : bsw::bus_names) {
		const auto &port = slots[bsw::bus_index(bus)].port;
		if (port && port->descriptor() == fd) {
			return bus;
		}
	}
	return 0;
}

/** @brief 隔离独立诊断通道。
 * @param[in] bus 绑定的通道
 * @param[in] id 帧标识符
 * @return 地址由诊断端点独占时为真
 */
bool FramePorts::diagnostic(char bus, unsigned id) const
{
	return (local && bus == local->bus && (id == local->request || id == local->response)) ||
		std::any_of(remote.begin(), remote.end(), [bus, id](const auto &link) { return link.owns(bus, id); });
}

/** @brief 仅从绑定确定来源，驱动给出的通道号不能改变路由权限。
 * @param[in] bus 就绪通道
 * @return 帧、控制器事件或无数据
 */
std::optional<FrameInput> FramePorts::receive(char bus)
{
	const auto index = bsw::bus_index(bus);
	if (index >= slots.size() || !slots[index].port) {
		return {};
	}
	auto &slot = slots[index];
	if (slot.suspended) {
		return {};
	}
	auto input = slot.port->receive();
	if (const auto *result = std::get_if<PortResult>(&input)) {
		account(slot, *result);
		return {};
	}
	confirm(slot);
	if (const auto *event = std::get_if<bsw::BusEvent>(&input)) {
		return *event;
	}
	auto &frame = std::get<bsw::Frame>(input);
	frame.bus = bus;
	if (!frame.unsupported && diagnostic(bus, frame.id)) {
		return {};
	}
	timespec stamp{};
	if (clock_gettime(CLOCK_TAI, &stamp) == 0) {
		last_tai = static_cast<std::uint64_t>(stamp.tv_sec) * 1000000000 + static_cast<std::uint64_t>(stamp.tv_nsec);
	}
	return frame;
}

/** @brief 在调用驱动前执行统一的出口保护。
 * @param[in] frame 已由路由或管理服务授权的帧
 * @return 驱动完整接收数据时为真
 */
bool FramePorts::send(const bsw::Frame &frame)
{
	const auto index = bsw::bus_index(frame.bus);
	if (index >= slots.size() || !bsw::CanIf::accepts(frame) || diagnostic(frame.bus, frame.id)) {
		return false;
	}
	auto &slot = slots[index];
	if (!slot.port || slot.suspended || slot.listen || (!slot.fd && frame.format != bsw::Format::classic)) {
		return false;
	}
	const auto result = slot.port->send(frame);
	if (result != PortResult::ok) {
		account(slot, result);
		return false;
	}
	confirm(slot);
	return true;
}

/** @brief 汇总各端口报告的内核丢帧。
 * @return 累计丢帧数
 */
std::uint64_t FramePorts::dropped() const
{
	std::uint64_t total = 0;
	for (const auto &slot : slots) {
		if (slot.port) {
			total += slot.previous_drops + slot.port->counters().dropped;
		}
	}
	return total;
}

/** @brief 按端口提供的计数快照计算可观测负载。
 * @return 接收时间、无效包数和可用的千分比估算
 */
std::string FramePorts::metrics() const
{
	const auto elapsed = std::chrono::steady_clock::now() - started;
	const auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(elapsed).count();
	std::uint64_t invalid = 0;
	std::string row;
	for (char bus : bsw::bus_names) {
		const auto &slot = slots[bsw::bus_index(bus)];
		if (slot.port) {
			const auto stats = slot.port->counters();
			invalid += stats.invalid;
			if (slot.faults || slot.busy || slot.malformed) {
				const auto suffix = std::string("_") + bus + "=";
				row += " port_faults" + suffix + std::to_string(slot.faults) +
					" port_timeout" + suffix + std::to_string(slot.timeouts) +
					" port_offline" + suffix + std::to_string(slot.offline) +
					" port_busy" + suffix + std::to_string(slot.busy) +
					" port_invalid" + suffix + std::to_string(slot.malformed) +
					" reopens" + suffix + std::to_string(slot.reopens) +
					" reopen_errors" + suffix + std::to_string(slot.reopen_errors) +
					" rx_paused" + suffix + std::to_string(slot.suspended) +
					" rx_probing" + suffix + std::to_string(slot.probing && !slot.suspended) +
					" rx_recovered" + suffix + std::to_string(slot.recoveries);
			}
			if (stats.busy_ns && ns > 0) {
				row += std::string(" load_permille_") + bus + "=" +
					std::to_string((*stats.busy_ns + slot.previous_busy) * 1000 / static_cast<std::uint64_t>(ns));
			}
		}
	}
	return " tunnel_invalid=" + std::to_string(invalid) + " observed_tai_ns=" + std::to_string(last_tai) +
		" frame_batches=" + std::to_string(batches) + " frame_batch_peak=" + std::to_string(batch_peak) + row;
}
}
