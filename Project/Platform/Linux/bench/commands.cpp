#include "Platform/Linux/bench/commands.hpp"
#include "Platform/Linux/gnss/nmea.hpp"
#include "Platform/Linux/os/supervision.hpp"
#include <charconv>
#include <cctype>
#include <cstdlib>
#include <string_view>

namespace cp::host {
template<class T>
static bool number(std::string_view text, T &out, int base = 10)
{
	if (text.empty()) {
		return false;
	}
	auto end = text.data() + text.size();
	auto [pos, err] = std::from_chars(text.data(), end, out, base);
	return err == std::errc{} && pos == end;
}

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
	for (unsigned i = 0; i < f.length; ++i) {
		text += digits[f.data[i] >> 4];
		text += digits[f.data[i] & 15U];
	}
	return text;
}

static bool frame(Runtime &rt, std::string_view channel, std::string_view raw)
{
	bsw::Frame f;
	if ((channel != "A" && channel != "B") || raw.size() < 4 || raw.size() > 20 ||
	    raw.size() % 2 || raw[3] != '#' || !number(raw.substr(0, 3), f.id, 16)) {
		return false;
	}
	f.bus = channel.front();
	raw.remove_prefix(4);
	while (!raw.empty()) {
		if (!number(raw.substr(0, 2), f.data[f.length++], 16)) {
			return false;
		}
		raw.remove_prefix(2);
	}
	if (rt.record_bench) {
		rt.record_bench(f, rt.time_ms(), false);
	}
	rt.can(f);
	return true;
}

static bool in_range(Position p)
{
	return p.lat_e7 >= -900000000 && p.lat_e7 <= 900000000 &&
	       p.lon_e7 >= -1800000000 && p.lon_e7 <= 1800000000;
}

/** @brief 严格校验每条消息的边界、字段数和类型，输入失败不推进虚拟时间。 */
bool command(Runtime &rt, std::string_view line, bool live)
{
	if (line.size() > 127 || line.find('\0') != line.npos) {
		return false;
	}
	auto token = [&]() {
		while (!line.empty() && std::isspace(static_cast<unsigned char>(line.front()))) {
			line.remove_prefix(1);
		}
		std::size_t end = 0;
		while (end < line.size() && !std::isspace(static_cast<unsigned char>(line[end]))) {
			++end;
		}
		const auto field = line.substr(0, end);
		line.remove_prefix(end);
		return field;
	};
	const auto cmd = token();
	if (cmd.empty() || cmd.front() == '#') {
		return true;
	}
	if (rt.uses_transport() && (cmd == "LINK" || cmd == "LOGIN_OK" || cmd == "ACK")) {
		return false;
	}
	std::array<std::string_view, 5> args{};
	std::size_t n = 0;
	while (n < args.size() && !(args[n] = token()).empty()) {
		++n;
	}
	const auto arg = args.front();
	if (n == 0) {
		if (cmd == "RESOURCES") {
			rt.output.push_back(resources());
			return true;
		}
		if (cmd == "LOGIN_OK") {
			return rt.login();
		}
		if (cmd == "SOS" || cmd == "SOS_CLEAR") {
			rt.sos(cmd == "SOS");
			return true;
		}
		if (cmd == "BLE") {
			// 兼容旧台架的电量查询。通信状态统一由 COMM 提供。
			if (!rt.query("PERIPHERAL")) {
				return false;
			}
			rt.output.back().replace(0, 10, "BLE");
			return true;
		}
		return rt.query(cmd);
	}
	if (cmd == "PERIPHERAL" || cmd == "BLE") {
		if (n == 1 && (arg == "UP" || arg == "DOWN")) {
			return rt.simulate_peripheral({arg == "UP" ? PeripheralState::waiting : PeripheralState::offline});
		}
		int percent = 0;
		return n == 2 && arg == "SAMPLE" && number(args[1], percent) && percent >= 0 &&
		       percent <= 100 && rt.simulate_peripheral({PeripheralState::ready, percent});
	}
	if (cmd == "CELL" && n <= 2) {
		int quality = -1;
		if (n == 2 && (!number(args[1], quality) || quality < 0)) {
			return false;
		}
		return rt.simulate_radio(arg, quality);
	}
	if (rt.uses_modem() && cmd == "LINK") {
		return false;
	}
	if (!live && n == 2 && cmd == "BUS" && (arg == "A" || arg == "B") &&
	    (args[1] == "OFF" || args[1] == "RESTARTED")) {
		rt.bus_event(arg.front(), args[1] == "OFF" ? bsw::BusEvent::off : bsw::BusEvent::restarted);
		return true;
	}
	if (n == 2 && cmd == "ROUTE") {
		return (args[1] == "ON" || args[1] == "OFF") && rt.route_group(arg, args[1] == "ON");
	}
	if (n == 2 && cmd == "CAN") {
		return frame(rt, arg, args[1]);
	}
	if ((cmd == "FENCE" && n == 4) || (cmd == "GNSS" && n == 2) || (cmd == "IMU" && n == 3)) {
		std::array<int,4> v{};
		for (std::size_t i = 0; i < n; ++i) {
			if (!number(args[i], v[i]) || (cmd == "IMU" && (v[i] < -32000 || v[i] > 32000))) {
				return false;
			}
		}
		Position low{v[0],v[1]}, high{v[2],v[3]};
		if (cmd == "IMU") {
			rt.acceleration({v[0],v[1],v[2]});
		} else if (!in_range(low) || !in_range(high)) {
			return false;
		} else if (cmd == "GNSS") {
			rt.location(low);
		} else if (v[0] < v[2] && v[1] < v[3]) {
			rt.fence({low,high});
		} else {
			return false;
		}
		return true;
	}
	if (n != 1) {
		return false;
	}
	if (cmd == "ACC" && (arg == "0" || arg == "1")) {
		return rt.accessory(arg == "1");
	}
	if (cmd == "WAKE") {
		return rt.wake(arg);
	}
	if (cmd == "WAKE_TIMER") {
		Millis delay;
		return number(arg, delay) && rt.wake_timer(delay);
	}
	if (cmd == "SIGNAL") {
		return rt.signal_value(arg);
	}
	if (cmd == "TICK" || cmd == "ACK") {
		Millis value;
		if (!number(arg, value)) {
			return false;
		}
		if (cmd == "ACK") {
			return rt.ack(value);
		}
		if (live || value > UINT64_MAX - 60000 - rt.time_ms()) {
			return false;
		}
		rt.advance(rt.time_ms() + value);
	} else if (cmd == "BAT") {
		int mv;
		if (!number(arg, mv) || mv < 0 || mv > 30000) {
			return false;
		}
		rt.supply(mv);
	} else if (cmd == "IGN" && (arg == "0" || arg == "1")) {
		rt.ignition(arg == "1");
	} else if ((cmd == "LINK" || cmd == "TX") && (arg == "UP" || arg == "DOWN")) {
		if (cmd == "LINK") {
			return rt.link(arg == "UP");
		}
		rt.set_tx_online(arg == "UP");
	} else if (cmd == "NMEA") {
		auto fix = parse_rmc(arg);
		if (!fix) {
			return false;
		}
		rt.location(*fix);
	} else if (cmd == "OTA") {
		if (arg == "BEGIN") {
			return rt.ota(UpdateRequest::begin);
		}
		if (arg == "READY") {
			return rt.ota(UpdateRequest::ready);
		}
		if (arg == "OK" || arg == "FAIL") {
			return rt.ota(arg == "OK" ? UpdateRequest::confirm : UpdateRequest::cancel);
		}
		return false;
	} else if (cmd == "REMOTE") {
		rt.deny_control();
	} else if (cmd == "DID" && arg == "F189") {
		rt.output.emplace_back("DID F189 NCU-HOST-0.1");
	} else if (cmd == "UDS" && arg.size() % 2 == 0) {
		std::string pdu(arg);
		for (auto &ch : pdu) {
			auto byte = static_cast<unsigned char>(ch);
			if (!std::isxdigit(byte)) {
				return false;
			}
			ch = static_cast<char>(std::toupper(byte));
		}
		rt.diagnostic(pdu);
	} else {
		return false;
	}
	return true;
}
}
