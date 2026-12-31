#pragma once
#include "BSW/Communication/wire.hpp"
#include "RTE/ports.hpp"

namespace cp::bsw {
/** @brief 单服务 SOME/IP-SD 子集，最多一个回环心跳订阅。 */
class Discovery {
	std::uint16_t service_id;
	std::uint16_t group, event;
	std::uint16_t session = 0, notification = 0;
	std::uint16_t subscriber = 0;
	std::uint8_t counter = 0;
	unsigned max_ttl, heartbeat_ms;
	Millis expires = 0, next = 0;
	void header(Writer &out, unsigned length);
	bool reboot = true;
public:
	explicit Discovery(std::uint16_t id = 0x5100, std::uint16_t event_group = 0, std::uint16_t event_id = 0,
			   unsigned ttl_limit = 30, unsigned period = 500)
		: service_id(id), group(event_group), event(event_id), max_ttl(ttl_limit), heartbeat_ms(period) {}
	bool subscribe(View query, Writer &out, std::uint16_t source, Millis now);
	void advance(Millis now, bool awake);
	std::uint16_t heartbeat(Writer &out, Millis now);
	bool active() const { return subscriber != 0; }
	bool offer(View query, Writer &out, std::uint32_t address, std::uint16_t port);
};
}
