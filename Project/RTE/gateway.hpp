#pragma once
#include "Application/gateway_service/gateway_service.hpp"
#include "BSW/Communication/cansm.hpp"
#include "BSW/Communication/pdur.hpp"
#include "BSW/Communication/database.hpp"

namespace cp {
/** @brief 单线程网关通路，独立于车辆业务和通信会话。 */
class GatewayPath {
	bsw::PduR router;
	bool configured = false; ///< 显式策略优先于合成默认值
	std::array<std::optional<bsw::Database>, bus_limit> matrices{};
	std::size_t matrix_count = 0;
	Collection collect(const bsw::Frame &frame, Millis now);
	std::array<bsw::CanSM, bus_limit> buses{};
	bsw::Destinations available{}; ///< 端口已绑定且控制器在线
	bsw::Destinations paused{};
	std::function<void(char)> lost;
	void revoke(char bus);
	void invalidate_samples(char bus);
	std::size_t offline = 0;
	asw::Gateway counters;
	std::function<void(bool)> report_tx;
public:
	GatewayPath();
	void on_loss(std::function<void(char)> sink) { lost = std::move(sink); }
	void port_state(char bus, PortState state);
	void on_tx_fault(std::function<void(bool)> sink) { report_tx = std::move(sink); }
	void configure(bsw::RouteTable table);
	void install(bsw::PduR::Prepared &&plan) { router.install(std::move(plan)); configured = true; }
	Millis deadline() const { return router.deadline(); }
	void load_signals(bsw::Database candidate, char bus = 0);
	void load_signals(std::string_view data, char bus = 0) { load_signals(bsw::Database(data), bus); }
	void validate_signals() const;
	SignalMask signal_roles(char bus) const;
	void invalidate();
	std::string signal_value(std::string_view name, Millis now) const;
	void set_transmitter(std::function<bool(const bsw::Frame &)> transmit);
	void set_tx_online(bool enabled) { router.set_online(enabled); }
	const bsw::RouteTable &routes() const { return router.routes(); }
	const asw::Gateway &stats() const { return counters; }
	const bsw::CanSM &controller(char bus) const { return buses.at(bsw::bus_index(bus)); }
	bool online(char bus) const
	{
		return routes().contains(bus) && available[bsw::bus_index(bus)] && router.awake(bsw::bus_index(bus));
	}
	void signal(char bus, bsw::BusEvent event, Millis now);
	bsw::Destinations advance(Millis now, const bsw::RoutingPolicy &policy = bsw::RoutingPolicy{});
	bool request(char bus, bool enable, Millis now) { return router.request(bus, enable, now); }
	std::string network_status() const { return router.status(); }
	RouteResult receive(const bsw::Frame &frame, const bsw::RoutingPolicy &policy, Millis now);
	bsw::RoutingPolicy effective(bsw::RoutingPolicy policy) const;
};
}
