#include "RTE/gateway.hpp"
#include "BSW/Communication/tunnel.hpp"
#include <cassert>
#include <stdexcept>
#include <vector>

using namespace cp;
using namespace cp::bsw;

/** @brief 验证 ID 改写后的回路、管理地址占用及非法字段。 */
static void invalid_rules()
{
	for (const auto *rule : {
		"ROUTE A 101 1 BODY B TO=102\nROUTE B 102 1 BODY A TO=101",
		"ROUTE A 101 1 BODY B BITS=7,2,0,1",
		"ROUTE A 101 1 BODY B BITS=0,8,1,1",
		"ROUTE A 101 1 BODY B EVERY=10 TTL=10",
		"ROUTE A 101 1 BODY B MIN=1 MIN=2",
		"ROUTE A 101 64 BODY B IN=FD",
		"ROUTE B 101 9 BODY A IN=BRS",
		"NM B 102 1 100 200 30\nROUTE A 101 1 BODY B TO=102",
		"DIAG A 1001 700 708 35003\nROUTE B 222 1 BODY A TO=700",
		"BUS C can0 RX\nROUTE A 101 1 BODY C",
		"UDP C 35001 35002 RAW\nUDP D 35002 35001 SOMEIP",
		"ISOTP A 700 708\nROUTE B 112 1 BODY A TO=708",
		"ISOTP B 700 700", "ISOTP B 700 708\nDIAG B 1001 700 701 35003",
		"DIAG A 1001 700 708 35003\nDIAG A 1002 708 718 35006",
		"DIAG A 1001 700 708 35003\nDIAG B 1001 710 718 35006",
		"DIAG A 1001 700 708 35003\nDIAG B 1002 710 718 35003",
		"DIAG A 1001 700 708 35003\nDIAG B 1002 710 718 35006 1001",
		"DIAG A 1001 700 708 35003\nDIAG B 1002 710 718 35006\nROUTE A 123 1 BODY B TO=718",
		"TARGET A 1002 710 718 35003", "DIAG A 1001 700 708 35003\nTARGET B 1002 710 718 35003",
		"DIAG A 1001 700 708 35003\nTARGET A 1002 708 718 35003",
		"PORT C udp fake", "UDP C 35001 35002 RAW 1111 8222",
		"UDP C 35001 35002 SOMEIP 1111 1234",
		"VERSION 0", "VERSION 2\nVERSION 3"}) {
		try {
			static_cast<void>(RouteTable(std::string("BUS A a\nBUS B b FD\n") + rule));
			assert(false);
		} catch (const std::invalid_argument &) {
			continue;
		}
	}
}

/** @brief 验证全长 FD 及 SOME/IP 通知长度、会话和载荷。 */
static void packets()
{
	Tunnel tunnel;
	Frame source{.id = 0x123, .length = 64, .format = Format::brs};
	source.data.back() = 0xab;
	for (auto medium : {Medium::udp, Medium::someip}) {
		auto packet = tunnel.encode(source, medium);
		const auto bytes = std::span(packet.data).first(packet.size);
		assert(!tunnel.decode('C', medium, bytes.first(bytes.size() - 1)));
		const auto frame = tunnel.decode('C', medium, bytes);
		assert(frame && frame->data == source.data && frame->bus == 'C' && frame->format == Format::brs);
		if (medium == Medium::someip) {
			assert(!tunnel.decode('C', medium, bytes));
			assert(bytes[7] == 76 && bytes[14] == 2);
		}
	}
	Tunnel custom(Notification{0x5202, 0x8102});
	const auto packet = custom.encode(source, Medium::someip);
	const auto payload = std::span(packet.data).first(packet.size);
	Tunnel original;
	assert(!original.decode('B', Medium::someip, payload));
	assert(custom.decode('B', Medium::someip, payload));
	Database matrix("NCU2 1\n291 64 Last.Value 504 8 0 0 1 0 0 255 0 100 raw 1\n");
	assert(matrix.receive(source, 0).state == DecodeState::collected);
	assert(matrix.query("Last.Value", 0).find("value=171") != std::string::npos);
	source.length = 63;
	assert(!CanIf::accepts(source));
}

/** @brief 验证限频、周期覆盖、超时及单出口掉线后不重放。 */
static void timers()
{
	GatewayPath path;
	path.configure(RouteTable("BUS A a\nBUS B b\nBUS C c\n"
		"ROUTE A 100 2 BODY CB BITS=4,8,0,1 TO=111 EVERY=10 TTL=30\nROUTE A 101 2 BODY C MIN=5"));
	std::vector<Frame> sent;
	path.set_transmitter([&](const Frame &frame) {
		sent.push_back(frame);
		return true;
	});
	Frame sample{.id = 0x100, .length = 2, .data = {0xf0, 0x0a}};
	path.receive(sample, {}, 0);
	assert(sent.size() == 2 && sent[0].id == 0x111 && sent[0].data[0] == 0xaf && sent[0].length == 1);
	assert(sent[0].bus == 'B' && sent[1].bus == 'C');
	sample.data[0] = 0;
	const auto limited = path.receive(sample, {}, 4);
	assert(limited.state == RouteState::blocked && limited.delivery[1] == Delivery::blocked &&
	       limited.delivery[2] == Delivery::blocked && limited.delivery[0] == Delivery::none);
	path.signal('B', BusEvent::off, 5);
	path.advance(10);
	assert(sent.size() == 3 && sent.back().bus == 'C' && sent.back().data[0] == 0xa0);
	path.advance(34);
	assert(sent.size() == 3 && path.network_status().find("expired=1 periodic=1") != std::string::npos);
	sample.id = 0x101;
	assert(path.receive(sample, {}, 40).state == RouteState::forwarded);
	assert(path.receive(sample, {}, 44).state == RouteState::blocked);
	assert(path.receive(sample, {}, 45).state == RouteState::forwarded);
	sample.id = 0x100;
	assert(path.receive(sample, {}, 50).state == RouteState::forwarded);
	const auto before = sent.size();
	path.port_state('A', PortState::paused);
	path.port_state('A', PortState::available);
	path.advance(60);
	assert(sent.size() == before && path.controller('A').online());
	assert(path.stats().consistent());
}

/** @brief 验证周期槽按需分配、同刻撤销、到期顺序与换表清空。 */
static void deadlines()
{
	GatewayPath path;
	path.configure(RouteTable("BUS A a\nBUS B b\nROUTE A 102 0 BODY B EVERY=10 TTL=30\n"
		"ROUTE A 101 0 BODY B EVERY=10 TTL=30\nROUTE A 100 0 BODY B MIN=5\nROUTE A 103 0 BODY B"));
	std::vector<unsigned> ids;
	path.set_transmitter([&](const Frame &frame) {
		ids.push_back(frame.id);
		return true;
	});
	path.receive(Frame{.id = 0x102}, {}, 0);
	path.receive(Frame{.id = 0x101}, {}, 0);
	for (Millis now = 0; now < 10; ++now) {
		path.advance(now);
	}
	assert(path.network_status().ends_with("limit_slots=1 periodic_slots=2 missed=0 late_peak_ms=0 scans=1"));
	path.advance(10);
	assert(ids == std::vector<unsigned>({0x102, 0x101, 0x101, 0x102}));
	RoutingPolicy sleeping{};
	sleeping.awake = false;
	path.advance(10, sleeping);
	path.advance(20);
	assert(ids.size() == 4);
	path.receive(Frame{.id = 0x102}, {}, 21);
	path.configure(RouteTable("BUS A a\nBUS B b\nROUTE A 102 0 BODY B"));
	path.advance(31);
	assert(ids.size() == 5 && path.network_status().find("limit_slots=0 periodic_slots=0") != std::string::npos);
}

/** @brief 迟到只发一次，下一次仍落在原先的周期边界，失效后不得补发。 */
static void missed_periods()
{
	GatewayPath path;
	path.configure(RouteTable("BUS A a\nBUS B b\nROUTE A 100 0 BODY B EVERY=10 TTL=55"));
	unsigned sent = 0;
	path.set_transmitter([&](const Frame &) {
		++sent;
		return true;
	});
	path.receive(Frame{.id = 0x100}, {}, 0);
	path.advance(0);
	assert(path.deadline() == 10);
	path.advance(36);
	assert(sent == 2 && path.deadline() == 40);
	assert(path.network_status().find("missed=2 late_peak_ms=26") != std::string::npos);
	path.advance(40);
	assert(sent == 3 && path.deadline() == 50);
	path.advance(80);
	assert(sent == 3 && path.deadline() == UINT64_MAX);
	assert(path.network_status().find("missed=3 ") != std::string::npos);
}

/** @brief 迟到和发送失败都不得缩短最小间隔，过期优先于下一次投递。 */
static void minimum_and_expiry()
{
	GatewayPath path;
	path.configure(RouteTable("BUS A a\nBUS B b\nROUTE A 100 0 BODY B MIN=10 EVERY=10 TTL=39"));
	unsigned attempts = 0;
	path.set_transmitter([&](const Frame &) { return ++attempts != 2; });
	path.receive(Frame{.id = 0x100}, {}, 0);
	path.advance(19);
	assert(path.deadline() == 29 && attempts == 2 && path.stats().tx_fault());
	path.advance(20);
	assert(attempts == 2 && path.deadline() == 29);
	path.advance(29);
	assert(attempts == 3 && !path.stats().tx_fault() && path.deadline() == 39);
	path.advance(39);
	assert(attempts == 3 && path.deadline() == UINT64_MAX);
	assert(path.network_status().find("expired=1 periodic=1 failed=1") != std::string::npos);
}

/** @brief 新表接管后释放旧节点，周期槽只保留新表内的规则引用。 */
static void replace_periodic()
{
	GatewayPath path;
	path.configure(RouteTable("VERSION 1\nBUS A a\nBUS B b\nROUTE A 100 0 BODY B EVERY=10 TTL=30"));
	std::vector<unsigned> ids;
	path.set_transmitter([&](const Frame &frame) {
		ids.push_back(frame.id);
		return true;
	});
	path.receive(Frame{.id = 0x100}, {}, 0);
	{
		PduR::Prepared replacement(RouteTable("VERSION 2\nBUS A a\nBUS B b\nROUTE A 101 0 BODY B EVERY=20 TTL=50"));
		path.install(std::move(replacement));
		assert(replacement.table.version() == 1);
	}
	path.advance(10);
	path.receive(Frame{.id = 0x101}, {}, 10);
	path.advance(30);
	assert(ids == std::vector<unsigned>({0x100, 0x101, 0x101}));
}

/** @brief 验证主动心跳、被动唤醒与配置版本门槛。 */
static void management()
{
	const std::string text = "BUS A a\nBUS B b\nNM A 500 1 10 30 10\nROUTE A 100 0 ENERGY B\n";
	RouteTable initial("VERSION 1\n" + text);
	assert(initial.compatible(RouteTable("VERSION 2\n" + text)));
	assert(!initial.compatible(initial));
	GatewayPath path;
	path.configure(initial);
	unsigned sent = 0;
	path.set_transmitter([&](const Frame &) {
		++sent;
		return true;
	});
	path.advance(0);
	assert(sent == 1 && path.request('A', false, 0) && !path.request('B', true, 0));
	path.advance(30);
	assert(path.network_status().find("A=PREPARE") != std::string::npos);
	path.advance(40);
	assert(path.network_status().find("A=SLEEP") != std::string::npos);
	Frame data{.id = 0x100};
	assert(path.receive(data, {}, 41).state == RouteState::blocked);
	Frame heartbeat{.id = 0x500, .length = 8, .data = {2}};
	assert(path.receive(heartbeat, {}, 42).state == RouteState::observed);
	assert(path.receive(data, {}, 43).state == RouteState::forwarded && sent == 2);
}

/** @brief 验证 UDP 管理报文的本地释放、远程心跳以及总线故障优先级。 */
static void remote_management()
{
	GatewayPath path;
	path.configure(RouteTable("UDP D 30000 30001 RAW\nNM D 501 3 10 30 10\nBUS A a\nROUTE D 100 0 DRIVE A"));
	assert(path.request('D', false, 0));
	path.advance(40);
	Frame heartbeat{.id = 0x501, .length = 8, .data = {3}, .bus = 'D'};
	assert(path.receive(heartbeat, {}, 41).state == RouteState::rejected);
	heartbeat.data[0] = 4;
	path.signal('D', BusEvent::off, 42);
	assert(path.receive(heartbeat, {}, 43).state == RouteState::rejected);
	path.signal('D', BusEvent::restarted, 44);
	path.advance(144);
	assert(path.receive(heartbeat, {}, 145).state == RouteState::observed);
	assert(path.network_status().find("D=READY") != std::string::npos);
}

/** @brief 在无设备环境核对策略与传输契约。
 * @return 全部断言通过时为零
 */
int main()
{
	RouteTable custom("BUS H vcan2\nISOTP H 710 718\nUDP C 35001 35002 SOMEIP 5202 8102");
	assert(custom.allows_isotp() && custom.isotp().bus == 'H' && custom.isotp().request == 0x710);
	assert(custom.channel('C').notification.event == 0x8102);
	invalid_rules();
	const RouteTable links("BUS A a\nBUS B b\nDIAG A 1001 700 708 35003\nDIAG B 1002 700 708 35006");
	assert(links.diagnostics().size() == 2 && links.reserved('B', 0x708));
	assert(!links.compatible(RouteTable("VERSION 2\nBUS A a\nBUS B b\nDIAG A 1001 700 708 35003")));
	const RouteTable grouped("BUS A a\nDIAG A 1001 700 708 35003 0E10\nTARGET A 1002 710 718 35003");
	assert(grouped.diagnostics().back().tester == 0x0e10 && grouped.reserved('A', 0x718));
	packets();
	timers();
	deadlines();
	missed_periods();
	minimum_and_expiry();
	replace_periodic();
	management();
	remote_management();
	return 0;
}
