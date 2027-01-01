#pragma once
#include "RTE/ports.hpp"
#include "Application/command_service/command_service.hpp"
#include "Application/peripheral_service/peripheral_service.hpp"
#include "Application/network_service/network_service.hpp"
#include "RTE/ethernet.hpp"
#include "RTE/faults.hpp"
#include "RTE/scheduler.hpp"
#include "RTE/session.hpp"
#include "RTE/gateway.hpp"
#include "Application/vehicle_service/vehicle_service.hpp"
#include "Application/ecall_service/ecall_service.hpp"
#include "RTE/update.hpp"
#include "BSW/System/bswm.hpp"
#include "BSW/Diagnostics/dcm.hpp"
#include "BSW/Storage/nvm.hpp"
#include <functional>
#include <string>
#include <string_view>
#include <vector>
#include <utility>

namespace cp {
/** @brief 单写者 RTE，连接应用 runnable、BSW 服务和主机输入。 */
class Runtime final : public Outputs, public EthernetPort, public SessionPort {
	UpdateFlow updates;
	bool update_result(UpdateFlow::Result result);
	void save_command(std::string result);
	asw::PeripheralService peripheral;
	asw::CommandService commands;
	GatewayPath path;
	bool require_speed = false;
	void invalidate_vehicle(char bus);
	asw::Network network;
	asw::Vehicle vehicle;
	asw::Emergency emergency;
	SessionManager session;
	bsw::BswM power;
	FaultManager faults;
	bsw::Dcm local_dcm, bus_dcm;
	Scheduler schedule;
	void run_product();
	void run_network();
	bool read_query(std::string_view name, std::vector<std::string> &rows) const;
	std::uint64_t denied = 0;
	Conditions conditions() const;
	void report(Fault fault, bool active) override;
	void publish(Event event) override;
	bsw::NvM &memory;
	std::vector<std::string> output;
	std::uint64_t tp_errors = 0, log_drops = 0;
	std::function<void(const bsw::Frame &, Millis, bool)> record_bench;
	std::function<bool(Trigger, Millis)> record_trigger;
	std::function<std::string()> record_status;
public:
	void set_transmitter(std::function<bool(const bsw::Frame &)> transmit);
	void set_tx_online(bool online);
	bool route_group(std::string_view name, bool enabled);
	Millis time_ms() const override { return schedule.time(); }
	void connect_log(std::function<void(Millis, Fault, bool)> sink) { faults.connect(std::move(sink)); }
	void log_overflow(std::uint64_t count) { log_drops = count; }
	void tp_error() { ++tp_errors; }
	void emit(std::string message) { output.push_back(std::move(message)); }
	/** @brief 移交本轮输出，回放方可归还上一批已消费的缓冲区。
	 * @param[in] recycled 调用者已读完的批次，异步持有时不可归还
	 * @return 由调用者独占的本轮消息，顺序与发布顺序一致
	 */
	std::vector<std::string> drain(std::vector<std::string> recycled = {})
	{
		recycled.clear();
		return std::exchange(output, std::move(recycled));
	}
	void connect_recorder(decltype(record_bench) bench, decltype(record_trigger) trigger,
			      decltype(record_status) status_reader);
	void record(const bsw::Frame &frame, bool tx) const;
	Runtime(bsw::NvM &state, std::function<bool()> verifier);
	Runtime(const Runtime &) = delete;
	Runtime &operator=(const Runtime &) = delete;
	void load_signals(std::string_view data, char bus = 0) { path.load_signals(data, bus); }
	/** @brief 将已校验的矩阵移交网关，零通道沿用唯一采集源。
	 * @param[in] candidate 待接管的矩阵
	 * @param[in] bus 逻辑源通道
	 */
	void load_signals(bsw::Database candidate, char bus = 0)
	{
		path.load_signals(std::move(candidate), bus);
	}
	void validate_signals() const { path.validate_signals(); }
	bool permits_diagnostics(char bus) const { return awake() && path.online(bus); }
	bool request_network(char bus, bool enable) { return path.request(bus, enable, time_ms()); }
	std::string network_status() const { return path.network_status(); }
	bool reload_routes(bsw::PduR::Prepared &&plan);
	Millis route_deadline() const { return path.deadline(); }
	/** @brief 仅在启动期将数字和命名许可编入同一张路由表。
	 * @param[in] data 规则文件内容
	 * @param[in] catalog 与采集矩阵同时载入的源通道目录
	 */
	void load_routes(std::string_view data, const bsw::FrameCatalog &catalog = {})
	{
		path.configure(bsw::RouteTable(data, catalog));
	}
	const bsw::RouteTable &routes() const { return path.routes(); }
	bool signal_value(std::string_view name);
	RunScope can(const bsw::Frame &frame);
	void port_state(char bus, PortState state) { path.port_state(bus, state); }
	void require_speed_observation() { require_speed = true; }
	void bus_event(char bus, bsw::BusEvent event);
	bool checkpoint(Millis gap);
	std::string bus_diagnostic(std::string_view pdu);
	bsw::Snapshot snapshot() const override;
	void diagnostic_ip(bsw::DoIP &connection, bsw::Writer &out, bsw::View frame) const override;
	void reset_bus_diagnostic() { bus_dcm = {}; }
	void reset_controller() { local_dcm = {}; }
	void ignition(bool active);
	bool accessory(bool active);
	bool wake(std::string_view source);
	bool wake_timer(Millis delay);
	void location(Position fix);
	void fence(Fence bounds);
	void acceleration(Acceleration sample);
	void supply(int mv);
	void sos(bool active);
	bool awake() const override { return power.mode != Mode::sleep; }
	void enable_transport(bool needs_network, CommandPolicy policy)
	{
		commands.policy = policy;
		session.enable(needs_network);
	}
	bool uses_transport() const { return session.enabled(); }
	bool current_request(const SessionRequest &request) const override { return session.current(request); }
	std::optional<SessionRequest> take_request() override { return session.take(); }
	std::optional<SessionRequest> command_poll() const override;
	bool accept_command(std::uint64_t previous, std::string_view text) override;
	void enable_peripheral(bool simulated) { peripheral.enabled = true; peripheral.simulated = simulated; }
	void peripheral_sample(PeripheralSample sample) { peripheral.observe(sample, time_ms()); }
	bool simulate_peripheral(PeripheralSample sample);
	void enable_modem(bool simulated);
	bool uses_modem() const { return network.enabled; }
	bool transport_ready() const override { return awake() && (!session.needs_link() || !network.enabled || network.connected); }
	unsigned dial_attempts() const { return network.attempts; }
	bool dialing() const { return network.dial_requested(); }
	void radio(Radio sample);
	bool simulate_radio(std::string_view action, int signal);
	bool link(bool up) override;
	bool login() override;
	bool ack(std::uint64_t seq) override;
	void defer_images(std::function<bool()> submit) { updates.bind(std::move(submit)); }
	bool awaiting_image() const { return updates.waiting() == UpdateFlow::Source::local; }
	std::optional<bool> image_result(bool valid);
	bool ota(UpdateRequest request);
	void deny_control();
	void advance(Millis time);
	void dispatch(RunScope scope = RunScope::product);
	GatewayCounts gateway_counts() const
	{
		const auto &stats = path.stats();
		return {stats.rx, stats.tx, stats.failed, stats.blocked, stats.rejected, stats.unmatched,
			stats.observed, stats.bad_length};
	}
	std::uint64_t runs() const { return schedule.runs(); }
	std::uint64_t skipped() const { return schedule.skipped(); }
	std::uint64_t fast_runs() const { return schedule.fast_runs(); }
	std::string status() const;
	bool query(std::string_view name) { return read_query(name, output); }
	void clear_history() { faults.clear(); }
	bool mark_recording() { return record_trigger && record_trigger(Trigger::manual, time_ms()); }
	void diagnostic(std::string_view pdu);
};
}
