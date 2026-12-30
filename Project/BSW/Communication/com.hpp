#pragma once
#include "BSW/Communication/types.hpp"

namespace cp::bsw {
inline unsigned next_bit(unsigned pos, Order order)
{
	return order == Order::intel ? pos + 1 : (pos % 8 == 0 ? pos + 15 : pos - 1);
}
std::optional<std::int64_t> extract(Field field, std::span<const std::uint8_t> bytes);
std::optional<int> decode(Field field, std::span<const std::uint8_t> bytes);
bool valid(std::span<const Route> table);
struct Com {
	static Sample unpack(const Route &route, const Frame &frame);
};
}
