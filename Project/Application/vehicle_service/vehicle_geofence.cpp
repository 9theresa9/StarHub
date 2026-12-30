#include "Application/vehicle_service/vehicle_service.hpp"

namespace cp::asw {
void Vehicle::configure(Fence value)
{
	fence = value;
	inside.reset();
}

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
