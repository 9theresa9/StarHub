#include "Application/vehicle_service/vehicle_service.hpp"
#include <algorithm>
#include <limits>

namespace cp::asw {
/** @brief 处理 COM 解码后的物理量，拒绝无效样本并撤销旧值。 */
void Vehicle::receive(Sample sample, Millis now, Outputs &out)
{
	const auto [signal, value, flags] = sample;
	if (signal == Signal::none) {
		return;
	}
	const unsigned bit = 1U << static_cast<unsigned>(signal);
	bool valid = value >= 0;
	Event event = Event::vehicle;
	if (signal == Signal::speed) {
		valid &= value <= 30000;
		data.speed = valid ? std::optional{value} : std::nullopt;
		speed_until = now + 2000;
		if (valid) {
			out.report(Fault::speed_timeout, false);
		}
	} else if (signal == Signal::battery) {
		valid &= value <= 100 && flags >= 0 && flags <= 7;
		event = flags && (!data.soc || flags != data.alarms) ? Event::alarm : Event::battery;
		data.soc = valid ? std::optional{value} : std::nullopt;
		data.alarms = valid ? flags : 0;
		soc_until = now + 5000;
		if (valid) {
			out.report(Fault::battery_timeout, false);
		}
	} else {
		valid &= value <= 3;
		data.charge = valid ? std::optional{value} : std::nullopt;
		charge_until = now + 5000;
		event = Event::charging;
		if (valid) {
			out.report(Fault::charge_timeout, false);
		}
	}
	invalid_mask = valid ? invalid_mask & ~bit : invalid_mask | bit;
	out.report(Fault::invalid, invalid_mask != 0);
	if (valid) {
		out.publish(event);
	} else {
		++invalid;
	}
}

void Vehicle::start_trip(Millis now)
{
	++trip;
	start = integrated = now;
	elapsed = distance_units = 0;
}

/** @brief 积分区间截断至车速失效时刻，单位 0.01 km/h 乘毫秒。 */
void Vehicle::run(Millis now, Mode mode, Outputs &out)
{
	if (mode == Mode::driving) {
		elapsed = now - start;
		const auto end = std::min(now, speed_until);
		if (data.speed && end > integrated) {
			const auto delta = (end - integrated) * static_cast<Millis>(*data.speed);
			const auto room = std::numeric_limits<Millis>::max() - distance_units;
			distance_units += std::min(room, delta);
		}
		integrated = now;
	}
	auto expire = [&](auto &value, Millis until, Fault fault) {
		if (value && now >= until) {
			value.reset();
			out.report(fault, true);
		}
	};
	expire(data.speed, speed_until, Fault::speed_timeout);
	expire(data.soc, soc_until, Fault::battery_timeout);
	expire(data.charge, charge_until, Fault::charge_timeout);
	expire(data.fix, fix_until, Fault::gps_timeout);
	if (!data.fix) {
		inside.reset();
	}
}

void Vehicle::motion(Acceleration sample, Outputs &out)
{
	auto square = [](int n) { return std::int64_t{n} * n; };
	auto norm = square(sample.x_mg) + square(sample.y_mg) + square(sample.z_mg);
	bool previous = data.moving;
	bool impact = data.impact;
	data.moving = norm < 640000 || norm > 1440000;
	data.impact = norm >= 16000000;
	if (!impact && data.impact) {
		out.publish(Event::impact);
	} else if (previous != data.moving) {
		out.publish(Event::motion);
	}
}

void Vehicle::supply(int mv, Outputs &out)
{
	data.millivolts = mv;
	out.report(Fault::supply, mv < 9000 || mv > 16000);
	out.publish(Event::supply);
}
}
