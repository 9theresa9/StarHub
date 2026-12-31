#include "Platform/Linux/can/frame_port.hpp"
#include "Platform/Linux/os/fd.hpp"
#include "RTE/gateway.hpp"
#include <cassert>
#include <thread>
#include <cerrno>
#include <fcntl.h>
#include <stdexcept>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <unistd.h>

namespace {
using namespace cp;
using namespace cp::host;

/** @brief 使用 eventfd 模拟设备就绪，刻意返回错误来源以验证入口隔离。 */
class MemoryPort final : public FramePort {
	Fd event;
	unsigned failures = 0;
	bool passive = false, tx_offline = false;
	std::optional<bsw::Frame> queued;
public:
	explicit MemoryPort(const PortBinding &binding)
		: event(eventfd(binding.ingress ? 1U : 0U, EFD_NONBLOCK | EFD_CLOEXEC))
	{
		failures = binding.device == "unstable" ? 2U : 0U;
		passive = binding.device == "passive";
		tx_offline = binding.device == "tx_offline";
		if (binding.device == "blocking") {
			check(fcntl(event.get(), F_SETFL, 0));
		} else if (binding.device == "inherited") {
			check(fcntl(event.get(), F_SETFD, 0));
		}
		if (binding.ingress) {
			queued = bsw::Frame{.id = 0x321, .length = 1, .data = {0xab}, .bus = 'H'};
		}
	}
	int descriptor() const override { return event.get(); }
	PortCounters counters() const override { return {}; }
	PortCapabilities capabilities() const override { return {!passive, false}; }
	PortRead receive() override
	{
		if (failures) {
			--failures;
			return failures ? PortResult::offline : PortResult::timeout;
		}
		std::uint64_t n = 0;
		if (read(event.get(), &n, sizeof(n)) != sizeof(n) || !queued) {
			return PortResult::empty;
		}
		const auto frame = *queued;
		queued.reset();
		return frame;
	}
	PortResult send(const bsw::Frame &frame) override
	{
		if (tx_offline) {
			tx_offline = false;
			return PortResult::offline;
		}
		if (queued) {
			return PortResult::busy;
		}
		const std::uint64_t n = 1;
		if (write(event.get(), &n, sizeof(n)) != sizeof(n)) {
			return PortResult::busy;
		}
		queued = frame;
		return PortResult::ok;
	}
};

/** @brief 按实例构造测试驱动。
 * @param[in] binding 合成端口绑定
 * @return 独立设备
 */
std::unique_ptr<FramePort> open_memory(const PortBinding &binding)
{
	return std::make_unique<MemoryPort>(binding);
}

/** @brief 首次绑定离线设备，第一次重开失败，之后返回可读设备。
 * @param[in] binding 测试总线
 * @return 由接收表独占的设备
 */
std::unique_ptr<FramePort> replace_memory(const PortBinding &binding)
{
	static unsigned attempts = 0;
	++attempts;
	if (attempts == 2) {
		throw std::runtime_error("device absent");
	}
	const std::string name = attempts == 1 ? "unstable" : "healthy";
	return std::make_unique<MemoryPort>(PortBinding{binding.bus, name, binding.config, binding.ingress});
}

/** @brief 通过真实 epoll 分派一次模拟输入。
 * @param[in] ep 事件集合
 * @param[in] ports 已装配通道
 * @return 唯一就绪的逻辑通道
 */
char next_bus(int ep, const FramePorts &ports)
{
	epoll_event ready{};
	assert(epoll_wait(ep, &ready, 1, 100) == 1);
	return ports.channel(ready.data.fd);
}
}

/** @brief 验证外部驱动与默认路由共用权限、重映射及错误处理。
 * @return 全部断言通过时为零
 */
int main()
{
	using namespace cp;
	using namespace cp::host;
	Fd ep(epoll_create1(EPOLL_CLOEXEC));
	GatewayPath path;
	path.configure(bsw::RouteTable("PORT C memory input RX\nPORT D memory output\n"
				       "ROUTE C 321 1 BODY D TO=322"));
	const FrameDriver driver[] = {{"memory", open_memory}};
	const FrameDriver duplicate[] = {driver[0], driver[0]};
	const FrameDriver shadow[] = {{"udp", open_memory}};
	for (const auto invalid : {FrameDrivers{}, FrameDrivers{duplicate}, FrameDrivers{shadow}}) {
		try {
			FramePorts rejected(ep.get(), path.routes(), false, invalid);
			assert(false);
		} catch (const std::invalid_argument &) {
			continue;
		}
	}
	FramePorts ports(ep.get(), path.routes(), false, driver);
	path.set_transmitter([&](const bsw::Frame &frame) { return ports.send(frame); });
	assert(next_bus(ep.get(), ports) == 'C');
	const auto input = std::get<bsw::Frame>(ports.receive('C').value());
	assert(input.bus == 'C' && !ports.send(input));
	assert(path.receive(input, {}, 0).state == RouteState::forwarded);
	assert(path.receive(input, {}, 1).state == RouteState::failed);
	assert(next_bus(ep.get(), ports) == 'D');
	auto output = std::get<bsw::Frame>(ports.receive('D').value());
	assert(output.bus == 'D' && output.id == 0x322 && output.data[0] == 0xab);
	output.format = bsw::Format::fd;
	assert(!ports.send(output));
	assert(!ports.receive('Z') && !ports.receive('A'));
	assert(path.stats().consistent() && ports.dropped() == 0);
	assert(ports.metrics().find("port_busy_D=1") != std::string::npos);
	assert(ports.metrics().find(" observed_tai_ns=") != std::string::npos);
	assert(port_error(EAGAIN) == PortResult::busy && port_error(ENOBUFS) == PortResult::busy);
	assert(port_error(EIO) == PortResult::io && port_error(ENETDOWN) == PortResult::offline);
	assert(port_error(ETIMEDOUT) == PortResult::timeout);
	for (const auto *policy : {"PORT A memory passive", "PORT A memory classic FD",
				   "PORT A memory blocking", "PORT A memory inherited"}) {
		const bsw::RouteTable table(policy);
		try {
			FramePorts rejected(ep.get(), table, false, driver);
			assert(false);
		} catch (const std::invalid_argument &) {
			continue;
		}
	}
	FramePorts retry(ep.get(), bsw::RouteTable("PORT A memory unstable RX\nPORT B memory healthy RX\n"
						 "PORT C memory sink\nROUTE A 321 1 BODY C\nROUTE B 321 1 BODY C"),
			 false, driver);
	assert(!retry.receive('A') && retry.paused('A'));
	assert(next_bus(ep.get(), retry) == 'B' && retry.receive('B'));
	epoll_event ready{};
	retry.tick(99);
	assert(!retry.receive('A') && epoll_wait(ep.get(), &ready, 1, 0) == 0);
	retry.tick(100);
	assert(next_bus(ep.get(), retry) == 'A' && !retry.receive('A'));
	retry.tick(299);
	assert(epoll_wait(ep.get(), &ready, 1, 0) == 0);
	assert(retry.metrics().find("rx_paused_A=1") != std::string::npos);
	retry.tick(300);
	assert(next_bus(ep.get(), retry) == 'A' && retry.receive('A') && !retry.paused('A'));
	const auto stats = retry.metrics();
	for (auto field : {"port_faults_A=2", "port_timeout_A=1", "port_offline_A=1", "rx_recovered_A=1"}) {
		assert(stats.find(field) != std::string::npos);
	}
	const FrameDriver hotplug[] = {{"hotplug", replace_memory, true}};
	FramePorts rebuilt(ep.get(), bsw::RouteTable("PORT A hotplug lab RX\nCOLLECT A"), false, hotplug);
	assert(!rebuilt.receive('A') && rebuilt.paused('A'));
	const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
	for (Millis now = 100; rebuilt.paused('A') && std::chrono::steady_clock::now() < deadline; now += 100) {
		const auto changed = rebuilt.tick(now);
		assert(changed == (rebuilt.paused('A') ? 0 : 'A'));
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}
	assert(!rebuilt.paused('A') && next_bus(ep.get(), rebuilt) == 'A');
	assert(rebuilt.receive('A') && rebuilt.metrics().find("reopens_A=1 reopen_errors_A=1") != std::string::npos);
	path.set_transmitter({});
	GatewayPath isolated;
	isolated.configure(bsw::RouteTable("PORT A memory tx_offline\nPORT B memory source\n"
		"COLLECT A\nROUTE B 321 1 BODY A"));
	FramePorts pair(ep.get(), isolated.routes(), false, driver);
	unsigned edges = 0;
	pair.on_state([&](char bus, PortState state) {
		assert(bus == 'A');
		++edges;
		isolated.port_state(bus, state);
	});
	isolated.set_transmitter([&](const bsw::Frame &frame) { return pair.send(frame); });
	const auto source = std::get<bsw::Frame>(pair.receive('B').value());
	assert(isolated.receive(source, {}, 0).state == RouteState::failed);
	assert(pair.paused('A') && !isolated.online('A') && edges == 1);
	assert(isolated.receive(source, {}, 1).state == RouteState::blocked);
	isolated.signal('A', bsw::BusEvent::off, 1);
	pair.tick(100);
	assert(!pair.paused('A') && !isolated.online('A') && edges == 2);
	isolated.signal('A', bsw::BusEvent::restarted, 101);
	isolated.advance(201);
	assert(isolated.online('A'));
	unsigned consumed = 0;
	pair.drain('A', std::chrono::steady_clock::now(), [&](const FrameInput &) {
		++consumed;
		return true;
	});
	assert(consumed == 1 && pair.metrics().find("frame_batch_peak=1") != std::string::npos);
	assert(isolated.receive(source, {}, 202).state == RouteState::forwarded);
	isolated.set_transmitter({});
	FramePorts tx(ep.get(), bsw::RouteTable("PORT A memory tx_offline"), false, driver);
	const bsw::Frame frame_out{.id = 0x125};
	assert(!tx.send(frame_out) && tx.paused('A'));
	tx.tick(100);
	assert(tx.send(frame_out));
	assert(tx.metrics().find("rx_recovered_A=1") != std::string::npos);
	return 0;
}
