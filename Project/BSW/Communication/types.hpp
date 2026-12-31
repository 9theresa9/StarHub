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
enum class Format { classic, fd, brs };

/** @brief 只接受可由控制器 DLC 精确表达的有效载荷长度。
 * @param[in] format 帧格式
 * @param[in] length 有效载荷字节数
 * @return 无需隐式截断或补齐时为真
 */
constexpr bool valid_length(Format format, unsigned length)
{
	return format <= Format::brs && (length <= 8 || (format != Format::classic &&
		(length == 12 || length == 16 || length == 20 || length == 24 ||
		 length == 32 || length == 48 || length == 64)));
}

struct Frame {
	unsigned id = 0, length = 0;
	std::array<std::uint8_t, 64> data{};
	char bus = 'A';
	bool unsupported = false;
	Format format = Format::classic;
};
std::span<const Route> profile();
}
