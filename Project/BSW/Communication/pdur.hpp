#pragma once
#include "BSW/Communication/routes.hpp"
#include "BSW/Communication/network.hpp"
#include <functional>
#include <utility>
#include <vector>

namespace cp::bsw {
/** @brief 路由不读取 DBC 或车辆状态，仅依赖端口、策略与可用通道。 */
class PduR {
	RouteTable table;
	CanIf interface;
	struct Timer {
		Millis attempted = 0;
		bool used = false;
	};
	struct Scheduled {
		char source = 0;
		const Rule *rule = nullptr; ///< 当前只读表内的节点，换表时重建全部引用
		Timer rate{}; ///< 实际投递尝试时刻，供 MIN 判断
		Millis phase = 0; ///< 最近处理的计划发送点，不因迟到漂移
		Frame latest{};
		Destinations eligible{};
		Millis updated = 0;
		bool cached = false;
	};
	std::vector<Timer> limits;
	std::vector<Scheduled> scheduled;
	Millis next_due = UINT64_MAX, nm_due = UINT64_MAX;
	Millis late_peak = 0, missed = 0;
	RoutingPolicy last_policy{};
	Destinations last_available{};
	std::array<Network, bus_limit> networks{};
	std::uint64_t limited = 0, expired = 0, periodic = 0, failures = 0, scans = 0;
	std::array<char, bus_limit> managed{};
	std::size_t managed_count = 0;
	std::function<void(char)> sleep_sink;
	void advance_networks(Millis now, bool powered, const Destinations &available);
	void advance_sample(Scheduled &timer, Millis now, const RoutingPolicy &policy, const Destinations &available);
	RouteResult deliver(const Frame &frame, const Rule &rule, const Destinations &available) const;
public:
	PduR() = default;
	PduR(const PduR &) = delete;
	PduR &operator=(const PduR &) = delete;
	struct Prepared {
		RouteTable table;
		std::vector<Timer> limits;
		std::vector<Scheduled> scheduled;
		std::array<char, bus_limit> managed{};
		std::size_t managed_count = 0;
		explicit Prepared(RouteTable rules);
		Prepared(const Prepared &) = delete;
		Prepared &operator=(const Prepared &) = delete;
	};
	void configure(RouteTable rules) { install(Prepared(std::move(rules))); }
	void install(Prepared &&plan);
	Millis deadline() const { return next_due < nm_due ? next_due : nm_due; }
	void invalidate();
	void isolate(char bus);
	bool request(char bus, bool enabled, Millis now);
	bool awake(std::size_t index) const { return networks.at(index).awake(); }
	void advance(Millis now, const RoutingPolicy &policy, const Destinations &available);
	std::string status() const;
	const RouteTable &routes() const { return table; }
	void on_sleep(std::function<void(char)> sink) { sleep_sink = std::move(sink); }
	void observe(CanIf::Observer observer) { interface.observe(std::move(observer)); }
	void connect(CanIf::Sender sender) { interface.connect(std::move(sender)); }
	void set_online(bool enabled) { interface.set_online(enabled); }
	RouteResult receive(const Frame &frame, const RoutingPolicy &policy,
			    const Destinations &available, Millis now);
};
}
