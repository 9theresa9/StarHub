#include "Platform/Linux/bench/commands.hpp"
#include "Platform/Linux/gnss/nmea.hpp"
#include "Platform/Linux/os/supervision.hpp"
#include <charconv>
#include <cctype>
#include <array>
#include <span>
#include <string_view>

namespace cp::host {
/** @brief 要求数值占满整个字段，拒绝溢出和尾随字符。
 * @param[in] text 原始字段
 * @param[out] out 转换成功后使用的值
 * @param[in] base 进制
 * @return 数值合法时返回真
 */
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

/** @brief 校验经纬度的整数范围。
 * @param[in] p 放大一千万倍的坐标
 * @return 位于地理坐标范围内时返回真
 */
static bool in_range(Position p)
{
	return p.lat_e7 >= -900000000 && p.lat_e7 <= 900000000 &&
	       p.lon_e7 >= -1800000000 && p.lon_e7 <= 1800000000;
}

/** @brief 处理无参数命令，常驻模式由维护线程采集资源。
 * @param[in,out] rt 当前台架运行时
 * @param[in] cmd 操作名
 * @param[in] live 是否为常驻台架
 * @return 已受理时返回真
 */
static bool no_arguments(Runtime &rt, std::string_view cmd, bool live)
{
	if (cmd == "NETWORK") {
		rt.emit(rt.network_status());
		return true;
	}
	if (!live && cmd == "RESOURCES") {
		rt.emit(resources());
		return true;
	}
	if (cmd == "LOGIN_OK") {
		return rt.login();
	}
	if (cmd == "SOS" || cmd == "SOS_CLEAR") {
		rt.sos(cmd == "SOS");
		return true;
	}
	if (cmd == "CLEAR") {
		rt.clear_history();
		return true;
	}
	if (cmd == "MARK") {
		return rt.mark_recording();
	}
	return rt.query(cmd);
}

/** @brief 校验完整位置、围栏或加速度后一次性发布。
 * @param[in,out] rt 当前台架运行时
 * @param[in] cmd 操作名
 * @param[in] args 已核对个数的参数
 * @return 已受理时返回真
 */
static bool motion_input(Runtime &rt, std::string_view cmd, std::span<const std::string_view> args)
{
	const auto n = args.size();
	std::array<int, 4> v{};
	for (std::size_t i = 0; i < n; ++i) {
		if (!number(args[i], v[i]) || (cmd == "IMU" && (v[i] < -32000 || v[i] > 32000))) {
			return false;
		}
	}
	Position low{v[0], v[1]}, high{v[2], v[3]};
	if (cmd == "IMU") {
		rt.acceleration({v[0], v[1], v[2]});
	} else if (!in_range(low) || !in_range(high)) {
		return false;
	} else if (cmd == "GNSS") {
		rt.location(low);
	} else if (v[0] < v[2] && v[1] < v[3]) {
		rt.fence({low, high});
	} else {
		return false;
	}
	return true;
}

/** @brief 映射本地升级命令至统一升级端口。
 * @param[in,out] rt 当前台架运行时
 * @param[in] arg 单一参数
 * @return 已受理时返回真
 */
static bool upgrade_input(Runtime &rt, std::string_view arg)
{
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
}

/** @brief 校验台架电源、点火与唤醒输入。
 * @param[in,out] rt 当前台架运行时
 * @param[in] cmd 操作名
 * @param[in] arg 单一参数
 * @return 已受理时返回真
 */
static bool power_input(Runtime &rt, std::string_view cmd, std::string_view arg)
{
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
	if (cmd == "BAT") {
		int mv;
		if (!number(arg, mv) || mv < 0 || mv > 30000) {
			return false;
		}
		rt.supply(mv);
	} else if (cmd == "IGN" && (arg == "0" || arg == "1")) {
		rt.ignition(arg == "1");
	} else {
		return false;
	}
	return true;
}

/** @brief 分派单参数输入，禁止常驻模式推进虚拟时间。
 * @param[in,out] rt 当前台架运行时
 * @param[in] cmd 操作名
 * @param[in] arg 单一参数
 * @param[in] live 是否为常驻台架
 * @return 已受理时返回真
 */
static bool single_argument(Runtime &rt, std::string_view cmd, std::string_view arg, bool live)
{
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
		if (live || value > max_time_ms - rt.time_ms()) {
			return false;
		}
		rt.advance(rt.time_ms() + value);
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
		return upgrade_input(rt, arg);
	} else if (cmd == "REMOTE") {
		rt.deny_control();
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
		return power_input(rt, cmd, arg);
	}
	return true;
}

/** @brief 处理非 CAN 命令，配置真实传输时拒绝台架会话注入。
 * @param[in,out] rt 当前台架运行时
 * @param[in] cmd 命令名称
 * @param[in] args 已分隔的参数
 * @param[in] live 是否为常驻模式
 * @return 受理成功时返回真
 */
static bool control_command(Runtime &rt, std::string_view cmd, std::span<const std::string_view> args, bool live)
{
	if (rt.uses_transport() && (cmd == "LINK" || cmd == "LOGIN_OK" || cmd == "ACK")) {
		return false;
	}
	if (args.empty()) {
		return no_arguments(rt, cmd, live);
	}
	const auto n = args.size();
	const auto arg = args.front();
	if (cmd == "NM" && n == 2 && arg.size() == 1 && (args[1] == "REQUEST" || args[1] == "RELEASE")) {
		return rt.request_network(arg.front(), args[1] == "REQUEST");
	}
	if (cmd == "PERIPHERAL") {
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
	if (!live && n == 2 && cmd == "BUS" && arg.size() == 1 && rt.routes().contains(arg.front()) &&
	    (args[1] == "OFF" || args[1] == "RESTARTED")) {
		rt.bus_event(arg.front(), args[1] == "OFF" ? bsw::BusEvent::off : bsw::BusEvent::restarted);
		return true;
	}
	if (n == 2 && cmd == "ROUTE") {
		return (args[1] == "ON" || args[1] == "OFF") && rt.route_group(arg, args[1] == "ON");
	}
	if ((cmd == "FENCE" && n == 4) || (cmd == "GNSS" && n == 2) || (cmd == "IMU" && n == 3)) {
		return motion_input(rt, cmd, args);
	}
	return n == 1 && single_argument(rt, cmd, arg, live);
}

/** @brief 读取台架协议中的一个字段，接受 ASCII 空白和 CRLF。
 * @param[in,out] line 未处理的命令后缀
 * @return 借用原始输入的字段，剩余内容全为空白时返回空
 */
static std::string_view token(std::string_view &line)
{
	const auto space = [](char c) { return c == ' ' || (c >= '\t' && c <= '\r'); };
	while (!line.empty() && space(line.front())) {
		line.remove_prefix(1);
	}
	std::size_t end = 0;
	while (end < line.size() && !space(line[end])) {
		++end;
	}
	const auto field = line.substr(0, end);
	line.remove_prefix(end);
	return field;
}

/** @brief 校验完整命令后才记录和投递，保留 RTE 对本次输入的调度要求。
 * @param[in,out] rt 当前台架运行时
 * @param[in] line 单条命令，普通命令最多 127 字节，CAN 最多 159 字节
 * @param[in] live 常驻模式禁止注入时钟与控制器故障
 * @return 输入被拒绝时为空，否则返回所需的最小调度范围
 */
std::optional<RunScope> command(Runtime &rt, std::string_view line, bool live)
{
	if (line.size() > 159 || (line.size() > 127 && !line.starts_with("CAN ")) || line.find('\0') != line.npos) {
		return {};
	}
	const auto cmd = token(line);
	if (cmd.empty() || cmd.front() == '#') {
		return RunScope::product;
	}
	if (cmd == "CAN") {
		const auto channel = token(line);
		const auto raw = token(line);
		if (channel.size() != 1 || !rt.routes().contains(channel.front()) || !token(line).empty()) {
			return {};
		}
		const auto input = parse_frame(channel.front(), raw);
		if (!input) {
			return {};
		}
		rt.record(*input, false);
		return rt.can(*input);
	}
	std::array<std::string_view, 5> args{};
	std::size_t n = 0;
	while (n < args.size() && !(args[n] = token(line)).empty()) {
		++n;
	}
	if (!control_command(rt, cmd, std::span(args).first(n), live)) {
		return {};
	}
	return RunScope::product;
}
}
