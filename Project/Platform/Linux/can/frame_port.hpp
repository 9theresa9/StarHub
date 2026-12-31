#pragma once
#include "BSW/Communication/routes.hpp"
#include "BSW/Communication/cansm.hpp"
#include "Config/schedule.hpp"
#include <algorithm>
#include <chrono>
#include <functional>
#include <memory>
#include <utility>
#include <optional>
#include <vector>
#include <variant>

namespace cp::host {
using FrameInput = std::variant<bsw::Frame, bsw::BusEvent>;

struct PortBinding {
	char bus;
	const std::string &device;
	const bsw::Channel &config;
	bool ingress;
};

enum class PortResult { ok, empty, busy, invalid, timeout, offline, io };
using PortRead = std::variant<PortResult, bsw::Frame, bsw::BusEvent>;
PortResult port_error(int error);

struct PortCapabilities {
	bool transmit, fd;
	int interface_index = 0;
};

struct PortCounters {
	std::uint64_t dropped = 0, invalid = 0;
	std::optional<std::uint64_t> busy_ns; ///< 仅支持负载估算的驱动填写
};

/** @brief 单个非阻塞帧端口独占描述符，单次调用最多收发一个事件。 */
struct FramePort {
	virtual ~FramePort() = default;
	virtual int descriptor() const = 0;
	virtual PortCapabilities capabilities() const = 0;
	virtual PortRead receive() = 0;
	virtual PortResult send(const bsw::Frame &frame) = 0;
	virtual PortCounters counters() const = 0;
};

/** @brief 工厂在启动期或可选的恢复线程调用，驱动必须复制所需的装配参数。 */
struct FrameDriver {
	std::string_view name;
	std::unique_ptr<FramePort> (*open)(const PortBinding &);
	bool rebuild = false; ///< 工厂可在后台线程重建已移除设备
};
using FrameDrivers = std::span<const FrameDriver>;

/** @brief 固定容量端口表，按绑定确定来源、发送权限和诊断隔离。 */
class FramePorts {
	struct Recovery;
	struct Slot {
		char bus = 0;
		std::unique_ptr<FramePort> port;
		bool listen = false, fd = false;
		bool suspended = false, probing = false, rebuilding = false, replace = false;
		bool can_rebuild = false;
		std::uint64_t reopens = 0, reopen_errors = 0, previous_drops = 0, previous_busy = 0;
		Millis retry = 0, delay = 100;
		std::uint64_t busy = 0, faults = 0, timeouts = 0, recoveries = 0, malformed = 0, offline = 0;
	};
	std::unique_ptr<Recovery> recovery;
	int poller;
	void backoff(Slot &slot);
	void attach(const Slot &slot, const FramePort &port) const;
	Millis now = 0;
	unsigned suspended = 0, batch_peak = 0;
	std::uint64_t batches = 0;
	std::function<void(char, PortState)> state_sink;
	void transition(Slot &slot, PortState state);
	void confirm(Slot &slot);
	void account(Slot &slot, PortResult result);
	std::array<Slot, bus_limit> slots{};
	std::optional<bsw::LocalDiagnostic> local;
	std::vector<bsw::DiagnosticLink> remote;
	std::chrono::steady_clock::time_point started = std::chrono::steady_clock::now();
	std::uint64_t last_tai = 0;
	bool diagnostic(char bus, unsigned id) const;
public:
	FramePorts(int ep, const bsw::RouteTable &table, bool isotp, FrameDrivers drivers = FrameDrivers{});
	~FramePorts();
	void on_state(std::function<void(char, PortState)> sink) { state_sink = std::move(sink); }
	char tick(Millis time);
	int interface_index(char bus) const;
	char channel(int fd) const;
	unsigned paused_count() const { return suspended; }
	bool paused(char bus) const
	{
		const auto index = bsw::bus_index(bus);
		return index < slots.size() && slots[index].suspended;
	}
	std::optional<FrameInput> receive(char bus);
	/** @brief 单端口限量读取。每次就绪至少尝试一次，跨毫秒或遇到业务事件立即让出。
	 * @param[in] bus 已解析的通道
	 * @param[in] boundary 下一毫秒边界
	 * @param[in] consume 逐条同步处理，返回假表示结束本批
	 */
	template<class Consumer>
	void drain(char bus, std::chrono::steady_clock::time_point boundary, Consumer consume)
	{
		using Clock = std::chrono::steady_clock;
		const auto end = std::min(boundary, Clock::now() + config::frame_budget);
		unsigned count = 0;
		do {
			const auto input = receive(bus);
			if (!input) {
				break;
			}
			++count;
			if (!consume(*input)) {
				break;
			}
		} while (count < config::frame_batch && Clock::now() < end);
		if (count) {
			++batches;
			batch_peak = std::max(batch_peak, count);
		}
	}
	bool send(const bsw::Frame &frame);
	std::string metrics() const;
	std::uint64_t dropped() const;
};
}
