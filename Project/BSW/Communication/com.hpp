#pragma once
#include "BSW/Communication/types.hpp"

namespace cp::bsw {
std::optional<int> decode(Field field, std::span<const std::uint8_t> bytes);
bool valid(std::span<const Route> table);
struct Com {
	static Sample unpack(const Route &route, const Frame &frame);
};
}
