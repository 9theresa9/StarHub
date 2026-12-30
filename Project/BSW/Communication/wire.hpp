#pragma once
#include <cstdint>
#include <span>
#include <vector>

namespace cp::bsw {
using Bytes = std::vector<std::uint8_t>;
using View = std::span<const std::uint8_t>;

/** @brief 网络字节序。调用方先校验完整帧长，再取固定宽度字段。 */
inline std::uint64_t read_be(View field)
{
	std::uint64_t value = 0;
	for (auto octet : field) {
		value = (value << 8U) | octet;
	}
	return value;
}

inline void append_be(Bytes &out, std::uint64_t value, unsigned width)
{
	while (width > 0) {
		--width;
		out.push_back(static_cast<std::uint8_t>(value >> (width * 8U)));
	}
}
}
