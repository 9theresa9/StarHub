#pragma once
#include "RTE/ports.hpp"

namespace cp::asw {
struct Upgrade {
	Update state = Update::idle;
	std::uint64_t commits = 0, aborts = 0;
	bool request(UpdateRequest action, Millis now, Conditions conditions);
	bool run(Millis now, Conditions conditions);
private:
	Millis deadline = 0;
};
}
