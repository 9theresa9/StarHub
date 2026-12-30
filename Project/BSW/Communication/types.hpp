#pragma once
#include "RTE/ports.hpp"
#include "BSW/Communication/groups.hpp"
#include <span>

namespace cp::bsw {
enum class Order { intel, motorola };
struct Field {
	unsigned start = 0, width = 0;
	Order order = Order::intel;
	bool signed_value = false;
	std::int32_t factor = 1;
	std::uint32_t divisor = 1;
	std::int32_t offset = 0;
};
struct Route {
	unsigned id, length;
	Signal signal;
	Group group;
	Field value = {}, flags = {};
};
struct Frame {
	unsigned id = 0, length = 0;
	std::array<std::uint8_t, 8> data{};
	char bus = 'A';
	bool unsupported = false;
};
std::span<const Route> profile();
}
