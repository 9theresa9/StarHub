#include "BSW/Diagnostics/events.hpp"

namespace cp::bsw {
/** @brief 台架专用故障码。序列化以 DTC 为键，与配置顺序无关。 */
const EventTable &diagnostic_events()
{
	static constexpr EventTable events{{
		{Fault::invalid,         0xE10001},
		{Fault::speed_timeout,   0xE10002},
		{Fault::gps_timeout,     0xE10003},
		{Fault::tx,              0xE10004},
		{Fault::full,            0xE10005},
		{Fault::ack,             0xE10006},
		{Fault::battery_timeout, 0xE10007},
		{Fault::supply,          0xE10008},
		{Fault::charge_timeout,  0xE10009},
		{Fault::bus_a,           0xE1000A},
		{Fault::bus_b,           0xE1000B},
		{Fault::deadline,        0xE1000C},
		{Fault::bus_c,           0xE1000D},
		{Fault::bus_d,           0xE1000E},
		{Fault::bus_e,           0xE1000F},
		{Fault::bus_f,           0xE10010},
		{Fault::bus_g,           0xE10011},
		{Fault::bus_h,           0xE10012}
	}};
	static_assert([] {
		unsigned sources = 0;
		for (const auto &a : events) {
			const auto bit = static_cast<unsigned>(a.source);
			if (!bit || (bit & (bit - 1)) || (sources & bit) || !a.dtc || a.dtc > 0xFFFFFF) {
				return false;
			}
			sources |= bit;
			for (const auto &b : events) {
				if (a.source != b.source && a.dtc == b.dtc) {
					return false;
				}
			}
		}
		return true;
	}());
	return events;
}
}
