#pragma once
#include "BSW/Communication/routes.hpp"
#include <optional>

namespace cp::bsw {
/** @brief 私有 CAN 载荷，外层可选择 SOME/IP 通知头。 */
struct Datagram {
	std::array<std::uint8_t, 84> data{};
	std::size_t size = 0;
};

class Tunnel {
	Notification notification;
	unsigned outgoing = 0, incoming = 0;
public:
	explicit Tunnel(Notification profile = Notification{}) : notification(profile) {}
	Datagram encode(const Frame &frame, Medium medium);
	std::optional<Frame> decode(char bus, Medium medium, std::span<const std::uint8_t> bytes);
};
}
