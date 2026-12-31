#include "BSW/Communication/database.hpp"
#include "BSW/Communication/com.hpp"
#include <cmath>
#include <bitset>
#include <set>
#include <sstream>
#include <stdexcept>

namespace cp::bsw {
/** @brief 统一拒绝不满足矩阵约束的输入。
 * @param[in] ok 本项校验结果
 * @throws std::invalid_argument 任一字段非法
 */
static void require(bool ok)
{
	if (!ok) {
		throw std::invalid_argument("invalid NCU signal matrix");
	}
}

/** @brief 启动时验证信号范围、重叠、单位和业务角色唯一性。
 * @param[in] data 由 DBC 导入工具生成的 NCU2 矩阵
 */
Database::Database(std::string_view data)
{
	std::istringstream in{std::string(data)};
	std::string version;
	unsigned count = 0;
	in >> version >> count;
	require(version == "NCU2" && count && count <= 4096);
	std::set<std::string> names, bindings;
	std::map<unsigned, std::bitset<512>> occupied;
	for (unsigned i = 0; i < count; ++i) {
		unsigned id, length, motorola, sign;
		Entry item{};
		auto &field = item.field;
		require(bool(in >> id >> length >> item.name >> field.start >> field.width >> motorola >> sign
			>> item.factor >> item.offset >> item.low >> item.high >> item.fallback >> item.timeout >> item.role));
		unsigned fd = 0;
		require(bool(in >> fd) && fd <= 1);
		require(id < 2048 && length && valid_length(fd ? Format::fd : Format::classic, length) &&
			motorola <= 1 && sign <= 1 &&
			field.width && field.width <= 32 && item.timeout && item.timeout <= 60000 &&
			item.factor != 0 && item.low <= item.high && item.name.size() <= 96 &&
			item.name.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.") == item.name.npos &&
			names.insert(item.name).second);
		if (item.role != "raw") {
			require((item.role == "speed" || item.role == "soc" || item.role == "charge" ||
				item.role == "alarms") && bindings.insert(item.role).second);
		}
		field.order = motorola ? Order::motorola : Order::intel;
		field.signed_value = sign != 0;
		auto &message = messages[id];
		require(!message.length || (message.length == length && message.fd == bool(fd)));
		message.fd = bool(fd);
		message.length = length;
		auto &mask = occupied[id];
		auto pos = field.start;
		for (unsigned bit = 0; bit < field.width; ++bit) {
			require(pos < length * 8 && !mask.test(pos));
			mask.set(pos);
			pos = next_bit(pos, field.order);
		}
		message.fields.push_back(std::move(item));
	}
	in >> std::ws;
	require(in.eof());
	for (const auto &[id, message] : messages) {
		Millis alarm = 0, soc = 0;
		for (const auto &field : message.fields) {
			if (field.role != "raw") {
				const auto role = field.role == "speed" ? Signal::speed :
					field.role == "charge" ? Signal::charging : Signal::battery;
				roles[static_cast<unsigned>(role)] = true;
			}
			if (field.role == "alarms") {
				alarm = field.timeout;
			} else if (field.role == "soc") {
				soc = field.timeout;
			}
		}
		require(!alarm || alarm == soc);
	}
}

/** @brief 仅更新信号质量与采样值，不参与网关发送决策。
 * @param[in] frame 已由 CanIf 校验的帧
 * @param[in] now 单调时间，单位毫秒
 * @return 未命中、长度异常或本次采集结果
 */
Collection Database::receive(const Frame &frame, Millis now)
{
	const auto match = messages.find(frame.id);
	if (match == messages.end()) {
		return {};
	}
	auto &message = match->second;
	if (message.fd != (frame.format != Format::classic) || frame.length != message.length) {
		return {DecodeState::bad_length};
	}
	Collection result{DecodeState::collected};
	const auto data = std::span(frame.data).first(frame.length);
	int flags = 0;
	for (auto &entry : message.fields) {
		const auto raw = extract(entry.field, data);
		entry.value = std::fma(static_cast<double>(raw.value_or(0)), entry.factor, entry.offset);
		entry.valid = raw && entry.value >= entry.low && entry.value <= entry.high;
		entry.until = now + entry.timeout;
		if (entry.role == "raw") {
			continue;
		}
		const bool speed = entry.role == "speed";
		const double physical = speed ? entry.value * 100 : entry.value;
		const int maximum = speed ? 30000 : entry.role == "soc" ? 100 : entry.role == "charge" ? 3 : 7;
		entry.valid = entry.valid && physical >= 0 && physical <= maximum + 1e-7 &&
			(speed || std::abs(std::round(physical) - physical) < 1e-7);
		const auto value = entry.valid ? static_cast<int>(std::round(physical)) : -1;
		if (entry.role == "alarms") {
			flags = value;
		} else {
			const auto signal = speed ? Signal::speed : entry.role == "soc" ? Signal::battery : Signal::charging;
			result.samples[static_cast<unsigned>(signal)] = Sample{signal, value, 0, entry.timeout};
		}
	}
	if (auto &soc = result.samples[static_cast<unsigned>(Signal::battery)]) {
		soc->flags = flags;
	}
	return result;
}

/** @brief 读取物理量并根据采样期限标注质量。
 * @param[in] name 信号全名
 * @param[in] now 单调时间，单位毫秒
 * @param[in] online 采集通道是否可用
 * @return 名称未知返回空，样本无效或过期时使用替代值
 */
std::string Database::query(std::string_view name, Millis now, bool online) const
{
	for (const auto &[id, message] : messages) {
		for (const auto &entry : message.fields) {
			if (name == entry.name) {
				static constexpr std::array labels{"OFFLINE", "MISSING", "STALE", "INVALID", "VALID"};
				const auto state = quality(online, entry.until, entry.valid, now);
				std::ostringstream out;
				out << "SIGNAL " << name << " quality=" << labels.at(static_cast<std::size_t>(state))
				    << " value=" << (state == SignalQuality::valid ? entry.value : entry.fallback);
				return out.str();
			}
		}
	}
	return {};
}

/** @brief 清空全部信号的有效期，休眠唤醒后必须重新采样。 */
void Database::invalidate()
{
	for (auto &[id, message] : messages) {
		for (auto &entry : message.fields) {
			entry.until = 0;
		}
	}
}
}
