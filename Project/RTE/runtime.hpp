#pragma once
#include "RTE/ports.hpp"
#include "Application/gateway_service/gateway_service.hpp"
#include "Application/vehicle_service/vehicle_service.hpp"
#include "Application/ecall_service/ecall_service.hpp"
#include "Application/ota_service/ota_service.hpp"
#include "Application/platform_service/platform_service.hpp"
#include "BSW/Communication/pdur.hpp"
#include "BSW/Diagnostics/dem.hpp"
#include "BSW/System/bswm.hpp"
#include "BSW/Storage/nvm.hpp"
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace cp {
/** @brief 单写者 RTE，连接应用 runnable、BSW 服务和主机输入。 */
class Runtime final : public Outputs {
	std::function<bool()> verify_image;
	asw::Gateway gateway;
	asw::Vehicle vehicle;
	asw::Emergency emergency;
	asw::Upgrade upgrade;
	asw::Telematics cloud;
	bsw::BswM power;
	bsw::Dem dem;
	Millis next_report = 0;
	std::uint64_t denied = 0;
	Conditions conditions() const;
	void report(Fault fault, bool active) override;
	void save_diagnostics();
	void publish(Event event) override;
	bsw::PduR router;
	bsw::NvM &memory;
	Millis now = 0;
public:
	void set_transmitter(std::function<bool(const bsw::Frame &)> transmit);
	void set_tx_online(bool online);
	bool route_group(std::string_view name, bool enabled);
	Millis time_ms() const { return now; }
	std::vector<std::string> output;
	Runtime(bsw::NvM &state, std::function<bool()> verifier);
	Runtime(const Runtime &) = delete;
	Runtime &operator=(const Runtime &) = delete;
	void can(bsw::Frame frame);
	void ignition(bool active);
	void location(Position fix);
	void fence(Fence bounds);
	void acceleration(Acceleration sample);
	void supply(int mv);
	void sos(bool active);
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
