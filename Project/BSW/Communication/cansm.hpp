#pragma once
#include "RTE/ports.hpp"
#include <string_view>

namespace cp::bsw {
enum class BusEvent { off, restarted };

/** @brief 单个控制器的可用状态。恢复必须有驱动确认，计时本身不能解除 Bus-Off。 */
class CanSM {
	enum class State { online, off, settling };
	State state = State::online;
	Millis resume_at = 0;
	std::uint64_t failures = 0;
public:
	bool online() const { return state == State::online; }
	std::uint64_t count() const { return failures; }
	std::string_view label() const;
	void signal(BusEvent event, Millis now);
	bool advance(Millis now);
};
}
