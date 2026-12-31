#pragma once
#include "BSW/Communication/wire.hpp"
#include "BSW/Communication/routes.hpp"
#include <array>
#include <span>

namespace cp::bsw {
/** @brief 一条 TCP 连接拥有一个激活状态和至多一个只读请求。 */
class DiagnosticRelay {
	unsigned address, tester, selected;
	bool active = false;
	std::array<std::uint8_t, 3> expected{};
	void header(Writer &out, unsigned type, std::size_t length) const;
public:
	explicit DiagnosticRelay(unsigned target, unsigned source = 0x0e00) : address(target), tester(source), selected(target) {}
	View request(Writer &out, View frame, std::span<const DiagnosticLink> targets = std::span<const DiagnosticLink>{});
	unsigned target() const { return selected; }
	void acknowledge(Writer &out, bool accepted) const;
	bool response(Writer &out, View pdu);
};
}
