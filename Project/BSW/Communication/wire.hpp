#pragma once
#include <algorithm>
#include <cstdint>
#include <span>
#include <stdexcept>

namespace cp::bsw {
using View = std::span<const std::uint8_t>;
using Buffer = std::span<std::uint8_t>;

/** @brief 非拥有型写入器。每个端点独占固定缓冲区，响应直接写进待发区。 */
class Writer {
	Buffer buffer;
	std::size_t used = 0;
public:
	explicit Writer(Buffer target) : buffer(target) {}
	Buffer data() const { return buffer.first(used); }
	Buffer claim(std::size_t count)
	{
		if (count > buffer.size() - used) {
			throw std::length_error("wire response exceeds configured bound");
		}
		auto field = buffer.subspan(used, count);
		used += count;
		return field;
	}
	void push_back(std::uint8_t value) { claim(1).front() = value; }
	void append(View value) { std::copy(value.begin(), value.end(), claim(value.size()).begin()); }
};

inline std::uint64_t read_be(View field)
{
	std::uint64_t value = 0;
	for (auto octet : field) {
		value = (value << 8U) | octet;
	}
	return value;
}

inline void append_be(Writer &out, std::uint64_t value, unsigned width)
{
	auto field = out.claim(width);
	while (width > 0) {
		field[--width] = static_cast<std::uint8_t>(value);
		value >>= 8U;
	}
}
}
