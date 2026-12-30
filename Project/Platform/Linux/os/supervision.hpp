#pragma once
#include <chrono>
#include <string>

namespace cp::host {
class Supervisor {
	using Clock = std::chrono::steady_clock;
	std::chrono::microseconds interval{};
	Clock::time_point last{};
public:
	Supervisor();
	void ready();
	void complete(bool healthy);
	void stopping();
};
std::string resources();
}
