#pragma once
#include "BSW/Communication/wire.hpp"

namespace cp::bsw {
/** @brief 单服务 SOME/IP-SD。只响应声明可接收单播的单条 FindService。 */
class Discovery {
	std::uint16_t session = 0;
	bool reboot = true;
public:
	bool offer(View query, Writer &out, std::uint32_t address, std::uint16_t port);
};
}
