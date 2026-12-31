#pragma once
#include <array>
#include <cstdint>
#include <cstddef>
#include <optional>

namespace cp {
using Millis = std::uint64_t;
inline constexpr Millis max_time_ms = UINT64_MAX - 3600000; ///< 为最长周期规则预留一小时
enum class RunScope { routing, product };
enum class PortState { available, paused };
enum class SignalQuality { offline, missing, stale, invalid, valid };

/** @brief 将来源许可、有效期和解码结论合并为单一质量。
 * @param[in] online 来源是否可通信
 * @param[in] until 失效的单调毫秒，零表示未观测
 * @param[in] valid 物理值是否合法
 * @param[in] now 本轮单调毫秒
 * @return 离线优先，其次判定缺失、过期和数值范围
 */
constexpr SignalQuality quality(bool online, Millis until, bool valid, Millis now)
{
	return !online ? SignalQuality::offline : !until ? SignalQuality::missing :
		now >= until ? SignalQuality::stale : valid ? SignalQuality::valid : SignalQuality::invalid;
}

enum class PeripheralState { offline, blocked, waiting, ready, stale, error };
struct PeripheralSample {
	PeripheralState state = PeripheralState::offline;
	int percent = -1;
};
enum class CommandPolicy { disabled, read, manage, bench };
enum class Trigger { none, manual, impact, sos };
enum class Access { offline, absent, locked, searching, occupied, lte, nr };
struct Radio {
	Access access = Access::offline;
	int signal = -1;
	bool bearer = false, failed = false;
};
enum class Mode { parked, driving, sleep };
enum class Session { offline, login, online };
enum class Update { idle, downloading, trial };
enum class UpdateRequest { begin, ready, confirm, cancel };
enum class Signal { speed, battery, charging, none };
enum class Event { vehicle, battery, alarm, position, enter, leave, impact, motion,
		   periodic, power, sos, charging, supply, trip_end, overspeed, alarm_clear };
enum class Fault : unsigned {
	invalid = 1, speed_timeout = 2, gps_timeout = 4, tx = 8, full = 16,
	ack = 32, battery_timeout = 64, supply = 128, charge_timeout = 256,
	bus_a = 512, bus_b = 1024, deadline = 2048,
	bus_c = 4096, bus_d = 8192, bus_e = 16384, bus_f = 32768, bus_g = 65536, bus_h = 131072
};

inline constexpr std::array bus_faults{Fault::bus_a, Fault::bus_b, Fault::bus_c, Fault::bus_d,
	Fault::bus_e, Fault::bus_f, Fault::bus_g, Fault::bus_h};
using SignalMask = std::array<bool, static_cast<std::size_t>(Signal::none)>;

struct Sample {
	Signal signal;
	int value;
	int flags = 0;
	Millis timeout = 0;
};
enum class DecodeState { ignored, collected, bad_length };
struct Collection {
	DecodeState state = DecodeState::ignored;
	std::array<std::optional<Sample>, 3> samples{};
};
enum class RouteState { rejected, unmatched, observed, bad_length, blocked, forwarded, failed };
enum class Delivery { none, blocked, sent, failed };
constexpr std::size_t bus_limit = bus_faults.size();
struct RouteResult {
	RouteState state = RouteState::rejected; ///< 每个输入帧唯一的转发结论
	Collection acquisition{}; ///< 采集结果不授予发送权限
	std::array<Delivery, bus_limit> delivery{}; ///< 各出口的独立结果
};
struct Position { int lat_e7, lon_e7; };
struct Fence { Position low, high; };
struct Acceleration { int x_mg, y_mg, z_mg; };
struct VehicleData {
	std::optional<int> speed, soc, charge;
	int alarms = 0;
	std::optional<Position> fix;
	bool moving = false, impact = false;
	int millivolts = 12000;
};
struct GatewayCounts {
	std::uint64_t rx, forwarded, failed, blocked, rejected, unmatched, observed, bad_length;
};

struct Conditions {
	Mode mode;
	bool sos;
	bool power_ok;
	bool connected;
	bool stationary = true;
	bool missing_required_speed = false;
	bool stopped() const { return mode == Mode::parked && !sos && power_ok && stationary; }
	bool update_allowed() const { return stopped() && !missing_required_speed; }
};

/** @brief 应用侧有类型的发送端口。所有调用均在同一个调度周期内完成。 */
struct Outputs {
	virtual void publish(Event event) = 0;
	virtual void report(Fault fault, bool active) = 0;
	virtual ~Outputs() = default;
};
}
