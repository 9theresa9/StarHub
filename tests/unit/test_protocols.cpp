#include "BSW/Communication/sd.hpp"
#include "BSW/Communication/e2e.hpp"
#include "BSW/Diagnostics/doip.hpp"
#include <cassert>

/** @brief 用合成单调时间验证订阅归属、续约、睡眠、到期与退订。 */
static void subscription()
{
	using namespace cp::bsw;
	std::array<std::uint8_t, 56> query{
		0xff, 0xff, 0x81, 0, 0, 0, 0, 48, 0, 0, 0, 1, 1, 1, 2, 0,
		0xc0, 0, 0, 0, 0, 0, 0, 16, 6, 0, 0, 16, 0x51, 0, 0, 1,
		1, 0, 0, 1, 0, 3, 0, 2, 0, 0, 0, 12, 0, 9, 4, 0,
		127, 0, 0, 1, 0, 17, 0x12, 0x34
	};
	std::array<std::uint8_t, 56> bytes{};
	Discovery sd(0x5100, 2, 0x8001);
	Writer ack(bytes);
	assert(!sd.subscribe(query, ack, 0x1235, 0));
	assert(!sd.subscribe(View(query).first(55), ack, 0x1234, 0));
	assert(sd.subscribe(query, ack, 0x1234, 0));
	assert(ack.data().size() == 44 && bytes[24] == 7 && bytes[35] == 1 && bytes[37] == 3);
	Writer notification(bytes);
	assert(!sd.heartbeat(notification, 499));
	assert(sd.heartbeat(notification, 500) == 0x1234 && notification.data().size() == 16);
	assert(read_be(notification.data().first(4)) == 0x51008001);
	query[55] = 0x35;
	Writer nack(bytes);
	assert(sd.subscribe(query, nack, 0x1235, 600) && bytes[35] == 0);
	query[55] = 0x34;
	Writer renewal(bytes);
	assert(sd.subscribe(query, renewal, 0x1234, 700));
	sd.advance(1000, true);
	assert(sd.active());
	sd.advance(1700, true);
	assert(!sd.active());
	Writer restart(bytes);
	assert(sd.subscribe(query, restart, 0x1234, 1800));
	sd.advance(1801, false);
	assert(!sd.active());
	Writer final_ack(bytes);
	assert(sd.subscribe(query, final_ack, 0x1234, 2000));
	Discovery fast(0x5100, 2, 0x8001, 1, 100);
	query[35] = 2;
	Writer excessive(bytes);
	assert(fast.subscribe(query, excessive, 0x1234, 0) && !fast.active() && bytes[35] == 0);
	query[35] = 1;
	Writer allowed(bytes);
	assert(fast.subscribe(query, allowed, 0x1234, 0) && fast.active());
	Writer pulse(bytes);
	assert(!fast.heartbeat(pulse, 99) && fast.heartbeat(pulse, 100) == 0x1234);
	assert(!fast.heartbeat(pulse, 101));
	query[35] = 0;
	Writer stop(bytes);
	assert(sd.subscribe(query, stop, 0x1234, 2001) && stop.data().empty() && !sd.active());
}

/** @brief 不打开网络接口即可验证诊断激活、服务发现拒绝路径和 P05 计数。
 * @return 断言通过时返回零
 */
int main()
{
	using namespace cp::bsw;
	std::array<std::uint8_t, 256> bytes{};
	Writer reply(bytes);
	subscription();
	Discovery sd;
	assert(!sd.offer({}, reply, 0, 0));
	assert(reply.data().empty());
	DoIP connection;
	Dem diagnostics;
	const std::uint8_t activation[]{2, 0xfd, 0, 5, 0, 0, 0, 7, 0x0e, 0, 0, 0, 0, 0, 0};
	connection.request(reply, activation, diagnostics, 0);
	assert(reply.data().size() == 17 && bytes[12] == 0x10);
	Writer invalid(bytes);
	connection.request(invalid, View(activation).first(10), diagnostics, 1);
	assert(invalid.data().size() == 9 && bytes[8] == 4);
	Profile5 receiver;
	std::array<std::uint8_t, 12> block{};
	Profile5::protect(block, 1, 0);
	assert(receiver.check(block, 1) == Profile5::Result::ok);
	assert(receiver.check(block, 1) == Profile5::Result::repeat);
	block[5] ^= 1;
	assert(receiver.check(block, 1) == Profile5::Result::crc);
	return 0;
}
