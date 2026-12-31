#pragma once
#include "BSW/Communication/wire.hpp"
#include "BSW/Diagnostics/dcm.hpp"

namespace cp::bsw {
/** @brief 单测试仪、单逻辑地址。路由激活和诊断会话都随 TCP 连接销毁。 */
class DoIP {
	std::uint16_t tester, entity;
	void addressed(Writer &out, std::uint16_t type, std::size_t size, std::uint16_t destination) const;
	bool activated = false;
	Dcm dcm;
public:
	explicit DoIP(std::uint16_t source = 0x0e00, std::uint16_t target = 0x1000) : tester(source), entity(target) {}
	void request(Writer &out, View frame, const Dem &dem, Millis now);
};
}
