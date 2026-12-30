#pragma once
#include "RTE/ports.hpp"

namespace cp::bsw {
/** @brief 仅由实时后端报告两个已完成周期之间的间隔。连续三个健康周期后解除故障。 */
class WdgM {
	unsigned healthy = 0;
public:
	static constexpr Millis budget_ms = 250;
	Millis max_gap = 0;
	std::uint64_t cycles = 0, misses = 0;
	bool overdue = false;
	void complete(Millis gap);
};
}
