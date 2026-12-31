#include "BSW/Diagnostics/relay.hpp"
#include <cassert>

/** @brief 验证路由激活前拒绝、只读授权与响应关联。
 * @return 全部断言通过时为零
 */
int main()
{
	using namespace cp::bsw;
	std::array<std::uint8_t, 128> bytes{};
	DiagnosticRelay relay(0x1001);
	const std::uint8_t activation[]{2, 0xfd, 0, 5, 0, 0, 0, 7, 0xe, 0, 0, 0, 0, 0, 0};
	std::uint8_t message[]{2, 0xfd, 0x80, 1, 0, 0, 0, 7, 0xe, 0, 0x10, 1, 0x22, 0xf1, 0x90};
	Writer reply(bytes);
	assert(relay.request(reply, message).empty() && reply.data()[12] == 2);
	reply = Writer(bytes);
	assert(relay.request(reply, activation).empty() && reply.data()[12] == 0x10);
	reply = Writer(bytes);
	message[11] = 2;
	assert(relay.request(reply, message).empty() && reply.data()[12] == 3);
	const DiagnosticLink extra[]{DiagnosticLink{'A', 0x1002, 0x710, 0x718, 35003, 0xe00, true}};
	reply = Writer(bytes);
	assert(relay.request(reply, message, extra).size() == 3 && relay.target() == 0x1002);
	relay.acknowledge(reply, true);
	assert(reply.data()[9] == 2);
	const std::uint8_t second[]{0x62, 0xf1, 0x90, 2};
	reply = Writer(bytes);
	assert(relay.response(reply, second) && reply.data()[9] == 2);
	message[11] = 1;
	message[12] = 0x2e;
	assert(relay.request(reply, message).empty());
	message[12] = 0x22;
	reply = Writer(bytes);
	assert(relay.request(reply, message).size() == 3);
	const std::uint8_t bad[]{0x62, 0xf1, 0x91};
	const std::uint8_t good[]{0x62, 0xf1, 0x90, 1};
	const std::uint8_t pending[]{0x7f, 0x22, 0x78};
	assert(!relay.response(reply, bad) && relay.response(reply, pending));
	reply = Writer(bytes);
	assert(relay.response(reply, good) && !relay.response(reply, good));
	assert(reply.data().size() == 16 && reply.data()[3] == 1);
	DiagnosticRelay custom(0x1001, 0x0e10);
	reply = Writer(bytes);
	assert(custom.request(reply, activation).empty() && reply.data()[12] == 0);
	const std::uint8_t other[]{2, 0xfd, 0, 5, 0, 0, 0, 7, 0xe, 0x10, 0, 0, 0, 0, 0};
	reply = Writer(bytes);
	assert(custom.request(reply, other).empty() && reply.data()[12] == 0x10);
	message[9] = 0x10;
	assert(custom.request(reply, message).size() == 3);
	reply = Writer(bytes);
	custom.acknowledge(reply, true);
	assert(reply.data()[11] == 0x10);
	return 0;
}
