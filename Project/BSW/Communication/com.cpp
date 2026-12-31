#include "BSW/Communication/com.hpp"
#include <bitset>
#include <limits>

namespace cp::bsw {
/** @brief 按 Intel 或 Motorola 位序提取原始值并进行符号扩展。
 * @param[in] f 起始位、宽度和编码规则
 * @param[in] bytes 至多 64 个有效载荷字节
 * @return 越界或非法字段返回空
 */
std::optional<std::int64_t> extract(Field f, std::span<const std::uint8_t> bytes)
{
	if (f.width == 0 || f.width > 32 || !f.factor || !f.divisor || bytes.size() > 64) {
		return {};
	}
	const bool intel = f.order == Order::intel;
	unsigned pos = f.start;
	std::int64_t raw = 0;
	for (unsigned i = 0; i < f.width; ++i) {
		if (pos >= bytes.size() * 8) {
			return {};
		}
		const auto bit = (static_cast<unsigned>(bytes[pos / 8]) >> (pos % 8)) & 1U;
		raw |= std::int64_t{bit} << (intel ? i : f.width - 1 - i);
		pos = next_bit(pos, f.order);
	}
	const auto limit = std::int64_t{1} << f.width;
	if (f.signed_value && raw >= limit / 2) {
		raw -= limit;
	}
	return raw;
}

/** @brief 将原始量按整数比例缩放并应用偏移。
 * @param[in] f 已配置的字段定义
 * @param[in] bytes 有效载荷
 * @return 无法提取或超出整数范围时返回空
 */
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

/** @brief 校验合成车型的标识符唯一性与信号边界。
 * @param[in] table 合成车型静态条目
 * @return 所有条目均可解码时返回真
 */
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

/** @brief 根据车型字段生成一个应用样本。
 * @param[in] route 匹配的车型条目
 * @param[in] frame 已校验长度的原始帧
 * @return 物理量及可选告警位
 */
Sample Com::unpack(const Route &route, const Frame &frame)
{
	const auto bytes = std::span(frame.data).first(frame.length);
	return {route.signal, decode(route.value, bytes).value_or(-1),
		route.signal == Signal::battery ? decode(route.flags, bytes).value_or(-1) : 0};
}
}
