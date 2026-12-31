#include "Application/vehicle_service/vehicle_service.hpp"

namespace cp::asw {
/** @brief 切换围栏时清除上一次的内外位置判定。
 * @param[in] value 通过范围校验的矩形边界
 */
void Vehicle::configure(Fence value)
{
	fence = value;
	inside.reset();
}

/** @brief 更新定位并在跨越围栏边界时附加进出事件。
 * @param[in] fix 经度与纬度，单位为千万分之一度
 * @param[in] now 定位时刻，单调毫秒
 * @param[in,out] out 定位事件与故障端口
 */
void Vehicle::locate(Position fix, Millis now, Outputs &out)
{
	data.fix = fix;
	fix_until = now + 10000;
	out.report(Fault::gps_timeout, false);
	out.publish(Event::position);
	if (fence) {
		const auto [low, high] = *fence;
		bool current = fix.lat_e7 >= low.lat_e7 && fix.lon_e7 >= low.lon_e7 &&
			       fix.lat_e7 <= high.lat_e7 && fix.lon_e7 <= high.lon_e7;
		if (inside && *inside != current) {
			out.publish(current ? Event::enter : Event::leave);
		}
		inside = current;
	}
}
}
