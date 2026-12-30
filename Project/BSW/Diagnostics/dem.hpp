#pragma once
#include "BSW/Diagnostics/events.hpp"
#include <string>
#include <string_view>

namespace cp::bsw {
struct FreezeFrame {
	Millis time_ms = 0;
	unsigned mode = 0;
	int supply_mv = 0, speed = -1, soc = -1;
};
struct EventRecord {
	static constexpr unsigned max_occurrences = 255;
	unsigned occurrences = 0;
	FreezeFrame last;
};

class Dem {
	std::array<EventRecord, std::tuple_size_v<EventTable>> records{};
	unsigned current = 0, stored = 0;
public:
	static constexpr unsigned available = 0x21;
	unsigned active() const { return current; }
	unsigned history() const { return stored; }
	unsigned status(Fault fault) const;
	const EventRecord *find(unsigned dtc) const;
	bool set(Fault fault, bool failed, const FreezeFrame &snapshot);
	bool clear_recovered();
	std::string encode() const;
	void restore(std::string_view block);
};
}
