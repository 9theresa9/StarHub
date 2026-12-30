#include "BSW/Diagnostics/dcm.hpp"
#include <charconv>

namespace cp::bsw {
static std::string hex(std::uint64_t n, unsigned bytes)
{
	std::string text(2U * bytes, '0');
	for (auto it = text.rbegin(); it != text.rend(); ++it) {
		*it = "0123456789ABCDEF"[n & 15U];
		n >>= 4;
	}
	return text;
}

static unsigned value(std::string_view field)
{
	unsigned number = 0;
	std::from_chars(field.data(), field.data() + field.size(), number, 16);
	return number;
}

/** @brief 记录 01 保存最近一次故障上升沿。FF 表示读取全部已支持记录。 */
static std::string read_record(unsigned sub, std::string_view pdu, const Dem &dem)
{
	if (pdu.size() != 12) {
		return "7F1913";
	}
	const auto id = value(pdu.substr(4, 6));
	const auto number = value(pdu.substr(10, 2));
	if (number != 1 && number != 0xFF) {
		return "7F1931";
	}
	for (const auto &config : diagnostic_events()) {
		if (config.dtc != id) {
			continue;
		}
		auto response = "59" + hex(sub, 1) + hex(id, 3) + hex(dem.status(config.source), 1);
		const auto *record = dem.find(id);
		if (!record || !record->occurrences) {
			return response;
		}
		if (sub == 6) {
			return response + "01" + hex(record->occurrences, 1);
		}
		const auto &f = record->last;
		// 五组本项目的台架 DID，无效车速和 SOC 全部置 1。
		return response + "0105" + "F1B0" + hex(f.time_ms, 8) +
		       "F1B1" + hex(f.mode, 1) + "F1B2" + hex(static_cast<unsigned>(f.supply_mv), 2) +
		       "F1B3" + hex(static_cast<unsigned>(f.speed), 2) +
		       "F1B4" + hex(static_cast<unsigned>(f.soc), 1);
	}
	return "7F1931";
}

static std::string read_dtc(unsigned sub, std::string_view pdu, const Dem &dem)
{
	if (sub == 4 || sub == 6) {
		return read_record(sub, pdu, dem);
	}
	const bool filtered = sub == 1 || sub == 2;
	if (!filtered && sub != 3 && sub != 0x0A) {
		return "7F1912";
	}
	if (pdu.size() != (filtered ? 6U : 4U)) {
		return "7F1913";
	}
	const auto mask = filtered ? value(pdu.substr(4, 2)) & Dem::available : 0U;
	std::string response = "59" + hex(sub, 1);
	if (sub != 3) {
		response += hex(Dem::available, 1);
	}
	unsigned count = 0;
	for (const auto &config : diagnostic_events()) {
		const auto status = dem.status(config.source);
		if (sub == 3) {
			if (status & 0x20U) {
				response += hex(config.dtc, 3) + "01";
			}
		} else if (!filtered || (status & mask)) {
			++count;
			if (sub != 1) {
				response += hex(config.dtc, 3) + hex(status, 1);
			}
		}
	}
	if (sub == 1) {
		response += "01" + hex(count, 2);
	}
	return response;
}

/** @brief 只读应用 PDU。抑制正响应位不影响负响应，空字符串表示无须回包。 */
std::string Dcm::diagnostic(std::string_view pdu, const Dem &dem, Millis now)
{
	if (pdu.size() < 2 || pdu.size() % 2 || pdu.find_first_not_of("0123456789ABCDEF") != pdu.npos) {
		return {};
	}
	if (now >= expires) {
		session = 1;
	}
	expires = now + 5000;
	if (pdu.starts_with("10")) {
		if (pdu.size() != 4) {
			return "7F1013";
		}
		const auto raw = value(pdu.substr(2));
		const auto requested = raw & 0x7FU;
		if (requested != 1 && requested != 3) {
			return "7F1012";
		}
		session = requested;
		return (raw & 0x80U) ? "" : "50" + hex(session, 1) + "003201F4";
	}
	if (pdu.starts_with("19") || pdu.starts_with("3E")) {
		if (pdu.size() < 4 || (pdu.starts_with("3E") && pdu.size() != 4)) {
			return "7F" + std::string(pdu.substr(0, 2)) + "13";
		}
		const auto raw = value(pdu.substr(2, 2));
		const auto sub = raw & 0x7FU;
		auto response = pdu.starts_with("19") ? read_dtc(sub, pdu, dem) :
				std::string(sub ? "7F3E12" : "7E00");
		if ((raw & 0x80U) && !response.starts_with("7F")) {
			return {};
		}
		return response;
	}
	if (!pdu.starts_with("22")) {
		return "7F" + std::string(pdu.substr(0, 2)) + "11";
	}
	// 台架最多一次读 8 个 DID，任一字段未知时不返回部分数据。
	if (pdu.size() < 6 || (pdu.size() - 2) % 4 != 0 || pdu.size() > 34) {
		return "7F2213";
	}
	std::string response = "62";
	for (std::size_t pos = 2; pos < pdu.size(); pos += 4) {
		const auto id = pdu.substr(pos, 4);
		response += id;
		if (id == "F189") {
			response += "4E43552D484F53542D302E31";
		} else if (id == "F186") {
			response += hex(session, 1);
		} else if (id == "F1A0" || id == "F1A1") {
			response += hex(id == "F1A0" ? dem.active() : dem.history(), 4);
		} else {
			return "7F2231";
		}
	}
	return response;
}
}
