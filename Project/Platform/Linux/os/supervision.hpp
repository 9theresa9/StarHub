#pragma once
#include <chrono>
#include <cstdint>
#include <string>

namespace cp::host {
struct Settings;
class Supervisor {
	using Clock = std::chrono::steady_clock;
	std::chrono::microseconds interval{};
	Clock::time_point last{}, deadline{};
	std::uint64_t skipped = 0;
	std::int64_t peak_us = 0, late_us = 0;
public:
	Supervisor();
	void configure(const Settings &settings, int timer);
	void sample(std::uint64_t ticks);
	std::string status() const;
	void ready();
	void complete(bool healthy);
	void stopping();
};
std::string resources();
}
