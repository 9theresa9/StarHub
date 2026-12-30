#pragma once
#include <array>
#include <cstdint>
#include <optional>

namespace cp {
using Millis = std::uint64_t;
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
	bus_a = 512, bus_b = 1024, deadline = 2048
};

struct Sample {
	Signal signal;
	int value;
	int flags = 0;
	Millis timeout = 0;
};
enum class RouteState { rejected, unmatched, bad_length, blocked, forwarded, failed };
struct RouteResult {
	RouteState state;
	std::array<std::optional<Sample>, 3> samples{};
	bool collected = false;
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
struct Conditions {
	Mode mode;
	bool sos;
	bool power_ok;
	bool connected;
};

/** @brief 应用侧有类型的发送端口。所有调用均在同一个调度周期内完成。 */
struct Outputs {
	virtual void publish(Event event) = 0;
	virtual void report(Fault fault, bool active) = 0;
	virtual ~Outputs() = default;
};
}
