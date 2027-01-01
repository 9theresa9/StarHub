#pragma once
#include <cstdint>
#include <deque>
#include <string>
#include <string_view>

namespace cp::bsw {
struct Record {
	std::uint64_t seq;
	std::string text;
};
struct NvM {
	std::deque<Record> pending;
	std::size_t pending_peak = 0; ///< 本次运行的待发记录峰值，包含启动恢复的积压量。
	std::uint64_t sequence = 0, dropped = 0, queued = 0;
	static constexpr std::size_t capacity = 64;
	bool push(std::string text);
	void pop();
	bool changed = false;
	std::string diagnostics;
	std::uint64_t command_id = 0;
	unsigned report_ms = 10000;
	std::string command_result = "NONE";
	std::string encode() const;
	void restore(std::string_view data);
};
}
