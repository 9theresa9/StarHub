#pragma once
#include "BSW/Communication/e2e.hpp"
#include "BSW/Security/secoc.hpp"

namespace cp::bsw {
struct Snapshot {
	std::uint16_t speed;
	std::uint8_t soc, charge;
	std::uint16_t supply;
	std::uint32_t faults;
};

struct EthernetStats {
	std::uint64_t served = 0, invalid = 0, auth = 0, replay = 0;
	std::uint64_t crc = 0, repeat = 0, sequence = 0, gaps = 0;
};

/** @brief 合成车型 SOME/IP TCP 只读服务。认证失败静默丢弃，不泄漏快照。 */
class SomeIp {
	std::uint16_t service_id, request_id, response_id;
	SecOC protection;
	Profile5 receiver;
	std::uint64_t freshness = 0;
	std::uint8_t tx = 0;
public:
	explicit SomeIp(std::uint16_t id = 0x5100, std::uint16_t rx = 0x5101, std::uint16_t tx_id = 0x5102)
		: service_id(id), request_id(rx), response_id(tx_id) {}
	void request(Writer &out, View frame, const Key &key, const Snapshot &data, EthernetStats &stats);
};
}
