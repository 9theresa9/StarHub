#include "RTE/gateway.hpp"
#include <cassert>
#include <stdexcept>
#include <vector>

/** @brief 校验扇出、独立故障恢复、采集与策略的正交性。
 * @return 全部断言通过返回零
 */
int main()
{
	using namespace cp;
	GatewayPath path;
	path.configure(bsw::RouteTable("BUS A x\nBUS B y\nBUS H z\nCOLLECT A\n"
		"ROUTE A 123 2 DRIVE BH\nROUTE H 124 0 BODY A"));
	std::vector<char> sent;
	bool fail = true;
	path.set_transmitter([&](const bsw::Frame &copy) {
		sent.push_back(copy.bus);
		return copy.bus != 'B' || !fail;
	});
	bsw::Frame frame{.id = 0x123, .length = 2};
	auto result = path.receive(frame, {}, 0);
	assert(frame.bus == 'A' && sent == std::vector<char>({'B', 'H'}));
	assert(result.state == RouteState::failed && path.stats().tx_fault());
	assert(result.acquisition.state == DecodeState::collected);
	path.signal('B', bsw::BusEvent::off, 1);
	path.signal('B', bsw::BusEvent::restarted, 2);
	fail = false;
	assert(!path.advance(101)[1]);
	result = path.receive(frame, {}, 101);
	assert(result.delivery[1] == Delivery::blocked && result.delivery[7] == Delivery::sent);
	assert(path.stats().tx_fault() && path.advance(102)[1]);
	path.receive(frame, {}, 102);
	assert(!path.stats().tx_fault());
	// 相同时间戳的普通规则逐帧投递，禁用分组只影响被选中的出口。
	const auto before = sent.size();
	for (unsigned i = 0; i < 32; ++i) {
		result = path.receive(frame, {}, 102);
		assert(result.state == RouteState::forwarded && result.delivery[1] == Delivery::sent &&
		       result.delivery[7] == Delivery::sent);
	}
	bsw::RoutingPolicy disabled;
	disabled.enabled.fill(false);
	result = path.receive(frame, disabled, 102);
	assert(result.state == RouteState::blocked && result.delivery[0] == Delivery::none &&
	       result.delivery[1] == Delivery::blocked && result.delivery[7] == Delivery::blocked);
	assert(sent.size() == before + 64 && path.network_status().find("limited=0 ") != std::string::npos);
	frame.bus = 'H';
	frame.id = 0x124;
	frame.length = 0;
	assert(path.receive(frame, {}, 103).delivery[0] == Delivery::sent);
	frame.unsupported = true;
	assert(path.receive(frame, {}, 104).state == RouteState::rejected);
	assert(path.stats().consistent());
	for (const auto *invalid : {"ROUTE A 123 2 DRIVE A", "ROUTE A 800 1 BODY B",
	     "ROUTE A 123 2 DRIVE BB", "BUS D x", "COLLECT C", "ROUTE A 123 9 BODY B",
	     "ROUTE A 123 2 BODY B\nROUTE B 123 1 DRIVE H\nROUTE H 123 2 ENERGY A",
	     "ROUTE A 123 2 DRIVE B\nROUTE A 123 2 DRIVE H"}) {
		try {
			static_cast<void>(bsw::RouteTable(std::string("BUS A x\nBUS B y\nBUS H z\n") + invalid));
			assert(false);
		} catch (const std::invalid_argument &) {
			continue;
		}
	}
	return 0;
}
