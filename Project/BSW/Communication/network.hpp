#pragma once
#include "BSW/Communication/canif.hpp"
#include "BSW/Communication/routes.hpp"

namespace cp::bsw {
/** @brief 单通道教学网络管理器，应用请求和外部心跳共用单调时间。 */
class Network {
	enum class State { active, ready, prepare, asleep };
	State state = State::active;
	bool requested = true;
	bool announced = false;
	Millis changed = 0, last = 0;
	std::uint64_t sent = 0, errors = 0;
public:
	void request(bool enable, Millis now);
	bool accept(const Frame &frame, const NetworkTiming &timing, Millis now);
	bool awake() const { return state == State::active || state == State::ready; }
	Millis advance(char bus, const NetworkTiming &timing, Millis now, bool online, const CanIf &port);
	std::string status() const;
};
}
