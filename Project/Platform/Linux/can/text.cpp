#include "Platform/Linux/can/text.hpp"
#include <charconv>

namespace cp::host {
/** @brief 以固定宽度十六进制解析 CAN 字段。
 * @param[in] text 待解析字段
 * @param[out] out 解析结果
 * @param[in] base 输入数值进制
 * @return 全部字符有效且未溢出时返回真
 */
template<class T>
static bool number(std::string_view text, T &out, int base)
{
	if (text.empty()) {
		return false;
	}
	auto end = text.data() + text.size();
	auto [pos, err] = std::from_chars(text.data(), end, out, base);
	return err == std::errc{} && pos == end;
}

/** @brief 格式化台架发出的经典或 FD 帧。
 * @param[in] f 路由器已校验的发送副本
 * @return 可读的 TX 行
 */
std::string render(const bsw::Frame &f)
{
	auto digits = "0123456789ABCDEF";
	std::string text = "TX ";
	text += f.bus;
	text += ' ';
	for (int shift : {8, 4, 0}) {
		text += digits[(f.id >> shift) & 15U];
	}
	text += '#';
	if (f.format != bsw::Format::classic) {
		text += f.format == bsw::Format::brs ? "#1" : "#0";
	}
	for (unsigned i = 0; i < f.length; ++i) {
		text += digits[f.data[i] >> 4];
		text += digits[f.data[i] & 15U];
	}
	return text;
}

/** @brief 解析台架输入，帧类型和标准标识符上限由 CanIf 判定。
 * @param[in] bus 已声明的源通道
 * @param[in] raw 三位标识符和最多 64 字节数据，双井号后为 BRS 位
 * @return 语法错误时返回空
 */
std::optional<bsw::Frame> parse_frame(char bus, std::string_view raw)
{
	bsw::Frame f;
	if (raw.size() < 4 || raw.size() > 134 ||
	    raw.size() % 2 || raw[3] != '#' || !number(raw.substr(0, 3), f.id, 16)) {
		return {};
	}
	f.bus = bus;
	raw.remove_prefix(4);
	if (raw.starts_with("#0") || raw.starts_with("#1")) {
		f.format = raw[1] == '1' ? bsw::Format::brs : bsw::Format::fd;
		raw.remove_prefix(2);
	}
	if (!bsw::valid_length(f.format, static_cast<unsigned>(raw.size() / 2))) {
		return {};
	}
	while (!raw.empty()) {
		if (!number(raw.substr(0, 2), f.data[f.length++], 16)) {
			return {};
		}
		raw.remove_prefix(2);
	}
	return f;
}
}
