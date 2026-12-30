#pragma once
#include "Platform/Linux/os/bounded_queue.hpp"
#include "Platform/Linux/os/fd.hpp"
#include "RTE/ports.hpp"
#include <atomic>
#include <thread>

namespace cp::host {
class FaultLog {
	struct Entry {
		Millis ms;
		Fault fault;
		bool active;
	};
	Fd directory;
	BoundedQueue<Entry, 64> queue;
	std::atomic<std::uint64_t> dropped{};
	std::jthread writer;
	bool write_entry(const Entry &entry) const;
public:
	explicit FaultLog(const char *folder);
	~FaultLog();
	void post(Millis ms, Fault fault, bool active);
	std::uint64_t lost() const { return dropped.load(); }
};
}
