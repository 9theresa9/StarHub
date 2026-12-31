#include "Application/vehicle_service/vehicle_service.hpp"
#include <sstream>

namespace cp::asw {
/** @brief 将车辆状态编码为与传输无关的业务记录。
 * @param[in] event 当前触发源
 * @param[in] now 单调时间，单位毫秒
 * @param[in] mode 电源模式
 * @param[in] active_faults 事件时刻的活动故障位
 * @return 与旧版队列兼容的文本，只有定位和紧急事件携带坐标
 */
std::string Vehicle::event_record(Event event, Millis now, Mode mode, unsigned active_faults) const
{
	static constexpr std::array labels{"VEHICLE","BATTERY","ALARM","POSITION","ENTER","EXIT",
					   "IMPACT","MOTION","PERIODIC","POWER","SOS","CHARGING","SUPPLY",
					   "TRIP_END","OVERSPEED","ALARM_CLEAR"};
	const auto &d = data;
	std::ostringstream msg;
	msg << labels.at(static_cast<unsigned>(event)) << " ms=" << now
	    << " power=" << static_cast<int>(mode) << " speed=" << d.speed.value_or(-1)
	    << " soc=" << d.soc.value_or(-1) << " alarms=" << (d.soc ? d.alarms : -1)
	    << " charge=" << d.charge.value_or(-1) << " mv=" << d.millivolts
	    << " gps=" << bool(d.fix) << " faults=" << active_faults << " trip=" << trip
	    << " meters=" << distance_units / 360000 << " moving=" << d.moving;
	if (event == Event::trip_end) {
		msg << " duration_ms=" << elapsed << " drive_ms=" << driving_ms
		    << " idle_ms=" << idle_ms << " max_speed=" << max_speed
		    << " overspeeds=" << overspeeds;
	}
	if (d.fix && (event == Event::position || event == Event::sos)) {
		msg << " lat=" << d.fix->lat_e7 << " lon=" << d.fix->lon_e7;
	}
	return msg.str();
}
}
