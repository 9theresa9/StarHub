#include "Application/vehicle_service/vehicle_service.hpp"
#include <algorithm>
#include <limits>

namespace cp::asw {
/** @brief 处理 COM 解码后的物理量，拒绝无效样本并撤销旧值。
 * @param[in] sample 车型角色、物理值及有效期
 * @param[in] now 观测时刻，单调毫秒
 * @param[in,out] out 业务与诊断输出
 */
void Vehicle::receive(Sample sample, Millis now, Outputs &out)
{
	const auto [signal, value, flags, timeout] = sample;
	if (signal == Signal::none) {
		return;
	}
	const unsigned bit = 1U << static_cast<unsigned>(signal);
	bool valid = value >= 0;
	Event event = Event::vehicle;
	if (signal == Signal::speed) {
		valid &= value <= 30000;
		data.speed = valid ? std::optional{value} : std::nullopt;
		speed_until = now + (timeout ? timeout : 2000);
		if (valid) {
			out.report(Fault::speed_timeout, false);
		}
	} else if (signal == Signal::battery) {
		valid &= value <= 100 && flags >= 0 && flags <= 7;
		event = flags && (!data.soc || flags != data.alarms) ? Event::alarm : Event::battery;
		if (data.soc && data.alarms && !flags) {
			event = Event::alarm_clear;
		}
		data.soc = valid ? std::optional{value} : std::nullopt;
		data.alarms = valid ? flags : 0;
		soc_until = now + (timeout ? timeout : 5000);
		if (valid) {
			out.report(Fault::battery_timeout, false);
		}
	} else {
		valid &= value <= 3;
		data.charge = valid ? std::optional{value} : std::nullopt;
		charge_until = now + (timeout ? timeout : 5000);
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

/** @brief 开始新行程，重置积分起点及超速锁存。
 * @param[in] now 点火时刻，单调毫秒
 */
void Vehicle::start_trip(Millis now)
{
	++trip;
	start = integrated = now;
	elapsed = distance_units = driving_ms = idle_ms = high_at = 0;
	max_speed = 0;
	overspeeds = 0;
	high_latched = false;
}

/** @brief 积分区间截断至车速失效时刻，单位 0.01 km/h 乘毫秒。
 * @param[in] now 单调毫秒
 * @param[in] mode 当前电源模式
 * @param[in,out] out 业务与诊断输出
 */
void Vehicle::run(Millis now, Mode mode, Outputs &out)
{
	if (mode == Mode::driving) {
		elapsed = now - start;
		const auto end = std::min(now, speed_until);
		if (data.speed && end > integrated) {
			if (*data.speed > 0) {
				driving_ms += end - integrated;
			} else {
				idle_ms += end - integrated;
			}
			const auto delta = (end - integrated) * static_cast<Millis>(*data.speed);
			const auto room = std::numeric_limits<Millis>::max() - distance_units;
			distance_units += std::min(room, delta);
		}
		integrated = now;
		if (data.speed && now < speed_until) {
			max_speed = std::max(max_speed, *data.speed);
		}
		if (!data.speed || now >= speed_until || *data.speed <= 11500) {
			high_at = 0;
			high_latched = false;
		} else {
			if (*data.speed < 12000) {
				high_at = 0;
			} else if (!high_at) {
				high_at = now + 1000;
			} else if (now >= high_at && !high_latched) {
				high_latched = true;
				++overspeeds;
				out.publish(Event::overspeed);
			}
		}
	}
	auto expire = [&](auto &value, Millis until, Fault fault) {
		if (value && quality(true, until, true, now) == SignalQuality::stale) {
			value.reset();
			out.report(fault, true);
		}
	};
	expire(data.speed, speed_until, Fault::speed_timeout);
	expire(data.soc, soc_until, Fault::battery_timeout);
	if (!data.soc) {
		data.alarms = 0;
	}
	expire(data.charge, charge_until, Fault::charge_timeout);
	expire(data.fix, fix_until, Fault::gps_timeout);
	if (!data.fix) {
		inside.reset();
	}
}

/** @brief 撤销离线来源的采样，不影响其他通道和定位。
 * @param[in] roles 按业务角色索引的失效掩码
 */
void Vehicle::invalidate(const SignalMask &roles)
{
	if (roles[static_cast<unsigned>(Signal::speed)]) {
		data.speed.reset();
		speed_until = 0;
		high_at = 0;
		high_latched = false;
	}
	if (roles[static_cast<unsigned>(Signal::battery)]) {
		data.soc.reset();
		data.alarms = 0;
	}
	if (roles[static_cast<unsigned>(Signal::charging)]) {
		data.charge.reset();
	}
}

/** @brief 休眠时清除全部车辆和定位样本。 */
void Vehicle::invalidate()
{
	invalidate({true, true, true});
	data.fix.reset();
	inside.reset();
}

/** @brief 按加速度模长区分运动变化与撞击边沿，同轮撞击优先。
 * @param[in] sample 三轴加速度，单位 mg
 * @param[in,out] out 事件发布端口
 */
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

/** @brief 更新供电观测并发布越界事件。
 * @param[in] mv 电源电压，单位毫伏
 * @param[in,out] out 供电诊断与业务事件端口
 */
void Vehicle::supply(int mv, Outputs &out)
{
	data.millivolts = mv;
	out.report(Fault::supply, mv < 9000 || mv > 16000);
	out.publish(Event::supply);
}
}
