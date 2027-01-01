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
		throw std::invalid_argument("invalid signal matrix layout");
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
	for (unsigned i = 0; i < count; ++i) {
		unsigned id, length, motorola, sign;
		Entry item{};
		auto &field = item.field;
		require(bool(in >> id >> length >> item.name >> field.start >> field.width >> motorola >> sign
			>> item.factor >> item.offset >> item.low >> item.high >> item.fallback >> item.timeout >> item.role));
		unsigned fd = 0;
		require(bool(in >> fd) && fd <= 1);
		require(id < 2048 && length && valid_length(fd ? Format::fd : Format::classic, length) &&
			motorola <= 1 && sign <= 1);
		field.order = motorola ? Order::motorola : Order::intel;
		field.signed_value = sign != 0;
		auto &message = messages[id];
		require(!message.length || (message.length == length && message.fd == bool(fd)));
		message.fd = bool(fd);
		message.length = length;
		message.fields.push_back(std::move(item));
	}
	in >> std::ws;
	require(in.eof());
	validate();
}

/** @brief 两种输入共用同一套位布局与角色校验，验证前矩阵不可发布。
 * @throws std::invalid_argument 位段越界、重叠、重名或角色冲突
 */
void Database::validate()
{
	std::set<std::string> names, bindings;
	for (const auto &[id, message] : messages) {
		std::bitset<512> mask;
		Millis alarm = 0, soc = 0;
		for (const auto &entry : message.fields) {
			require(entry.field.width && entry.field.width <= 32 && entry.timeout && entry.timeout <= 60000 &&
				entry.factor != 0 && entry.low <= entry.high && entry.name.size() <= 96 &&
				entry.name.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.") == entry.name.npos &&
				names.insert(entry.name).second);
			auto pos = entry.field.start;
			for (unsigned bit = 0; bit < entry.field.width; ++bit) {
				require(pos < message.length * 8 && !mask.test(pos));
				mask.set(pos);
				pos = next_bit(pos, entry.field.order);
			}
			if (entry.role != "raw") {
				require((entry.role == "speed" || entry.role == "soc" || entry.role == "charge" ||
					entry.role == "alarms") && bindings.insert(entry.role).second);
				const auto role = entry.role == "speed" ? Signal::speed :
					entry.role == "charge" ? Signal::charging : Signal::battery;
				roles[static_cast<unsigned>(role)] = true;
			}
			if (entry.role == "alarms") {
				alarm = entry.timeout;
			} else if (entry.role == "soc") {
				soc = entry.timeout;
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
