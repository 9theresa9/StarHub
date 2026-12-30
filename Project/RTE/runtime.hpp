#pragma once
#include "RTE/ports.hpp"
#include "Application/ble_service/ble_service.hpp"
#include "Application/network_service/network_service.hpp"
#include "BSW/Communication/someip.hpp"
#include "BSW/Diagnostics/doip.hpp"
#include "Application/gateway_service/gateway_service.hpp"
#include "Application/vehicle_service/vehicle_service.hpp"
#include "Application/ecall_service/ecall_service.hpp"
#include "Application/ota_service/ota_service.hpp"
#include "Application/platform_service/platform_service.hpp"
#include "BSW/Communication/pdur.hpp"
#include "BSW/Diagnostics/dem.hpp"
#include "BSW/System/bswm.hpp"
#include "BSW/Communication/cansm.hpp"
#include "BSW/Diagnostics/dcm.hpp"
#include "BSW/System/wdgm.hpp"
#include "BSW/System/journal.hpp"
#include "BSW/Storage/nvm.hpp"
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace cp {
enum class CloudKind { login, heartbeat, upload };
struct CloudRequest {
	CloudKind kind;
	std::uint64_t sequence = 0;
	unsigned retry = 0;
	std::string record{};
};


/** @brief 单写者 RTE，连接应用 runnable、BSW 服务和主机输入。 */
class Runtime final : public Outputs {
	std::function<bool()> verify_image;
	asw::BleService ble;
	asw::Gateway gateway;
	asw::Network network;
	asw::Vehicle vehicle;
	asw::Emergency emergency;
	asw::Upgrade upgrade;
	asw::Telematics cloud;
	bsw::BswM power;
	bsw::Dem dem;
	bsw::Dcm local_dcm, bus_dcm;
	bsw::CanSM bus_a, bus_b;
	bsw::WdgM watchdog;
	bsw::Journal journal;
	bsw::RoutingPolicy routing() const;
	Millis next_report = 0;
	std::uint64_t denied = 0;
	Conditions conditions() const;
	void report(Fault fault, bool active) override;
	void save_diagnostics();
	void publish(Event event) override;
	bsw::PduR router;
	bsw::NvM &memory;
	Millis now = 0;
	bool cloud_enabled = false;
	std::optional<CloudRequest> request_out;
public:
	void set_transmitter(std::function<bool(const bsw::Frame &)> transmit);
	void set_tx_online(bool online);
	bool route_group(std::string_view name, bool enabled);
	Millis time_ms() const { return now; }
	std::vector<std::string> output;
	std::uint64_t tp_errors = 0, log_drops = 0;
	std::function<void(Millis, Fault, bool)> fault_sink;
	std::function<void(const bsw::Frame &, Millis, bool)> record_bench;
	std::function<bool(Trigger, Millis)> record_trigger;
	std::function<std::string()> record_status;
	Runtime(bsw::NvM &state, std::function<bool()> verifier);
	Runtime(const Runtime &) = delete;
	Runtime &operator=(const Runtime &) = delete;
	void load_signals(std::string_view data) { router.database.emplace(data); }
	bool signal_value(std::string_view name);
	void can(bsw::Frame frame);
	void bus_event(char bus, bsw::BusEvent event);
	bool checkpoint(Millis gap);
	std::string bus_diagnostic(std::string_view pdu);
	bsw::Snapshot snapshot() const;
	void diagnostic_ip(bsw::DoIP &session, bsw::Writer &out, bsw::View frame) const;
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
	bool awake() const { return power.mode != Mode::sleep; }
	void enable_cloud() { cloud_enabled = true; }
	bool uses_cloud() const { return cloud_enabled; }
	std::optional<CloudRequest> take_request();
	void enable_ble(bool simulated) { ble.enabled = true; ble.simulated = simulated; }
	void ble_sample(BleSample sample) { ble.observe(sample, now); }
	bool simulate_ble(BleSample sample);
	void enable_modem(bool simulated);
	bool uses_modem() const { return network.enabled; }
	bool network_ready() const { return awake() && (!network.enabled || network.connected); }
	unsigned dial_attempts() const { return network.attempts; }
	bool dialing() const { return network.dial_requested(); }
	void radio(Radio report) { network.observe(report, now); }
	bool simulate_radio(std::string_view action, int signal);
	bool link(bool up);
	bool login();
	bool ack(std::uint64_t seq);
	bool ota(UpdateRequest request);
	void deny_control();
	void advance(Millis time);
	void dispatch();
	void status();
	bool query(std::string_view name);
	void diagnostic(std::string_view pdu);
};
}
