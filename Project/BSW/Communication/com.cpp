#include "BSW/Communication/com.hpp"
#include <bitset>
#include <limits>

namespace cp::bsw {
/** @brief 支持 DBC Intel 与 Motorola 位序。提取和有符号扩展完成后才缩放。 */
std::optional<std::int64_t> extract(Field f, std::span<const std::uint8_t> bytes)
{
	if (f.width == 0 || f.width > 32 || !f.factor || !f.divisor || bytes.size() > 8) {
		return {};
	}
	const bool intel = f.order == Order::intel;
	unsigned pos = f.start;
	std::int64_t raw = 0;
	for (unsigned i = 0; i < f.width; ++i) {
		if (pos >= bytes.size() * 8) {
			return {};
		}
		const auto bit = (unsigned(bytes[pos / 8]) >> (pos % 8)) & 1U;
		raw |= std::int64_t{bit} << (intel ? i : f.width - 1 - i);
		pos = next_bit(pos, f.order);
	}
	const auto limit = std::int64_t{1} << f.width;
	if (f.signed_value && raw >= limit / 2) {
		raw -= limit;
	}
	return raw;
}

std::optional<int> decode(Field f, std::span<const std::uint8_t> bytes)
{
	const auto raw = extract(f, bytes);
	if (!raw) {
		return {};
	}
	const auto value = *raw * f.factor / f.divisor + f.offset;
	if (value < std::numeric_limits<int>::min() || value > std::numeric_limits<int>::max()) {
		return {};
	}
	return static_cast<int>(value);
}

bool valid(std::span<const Route> table)
{
	std::bitset<2048> seen;
	const std::array<std::uint8_t, 8> zero{};
	for (auto r : table) {
		if (r.group >= Group::count || r.signal > Signal::none ||
		    r.id >= seen.size() || seen.test(r.id) || !r.length || r.length > zero.size()) {
			return false;
		}
		seen.set(r.id);
		const auto data = std::span(zero).first(r.length);
		if ((r.signal != Signal::none && !decode(r.value, data)) ||
		    (r.signal == Signal::battery && !decode(r.flags, data))) {
			return false;
		}
	}
	return !table.empty();
}

Sample Com::unpack(const Route &route, const Frame &frame)
{
	const auto bytes = std::span(frame.data).first(frame.length);
	return {route.signal, decode(route.value, bytes).value_or(-1),
		route.signal == Signal::battery ? decode(route.flags, bytes).value_or(-1) : 0};
}
}
