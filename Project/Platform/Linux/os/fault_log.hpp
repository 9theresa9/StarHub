#pragma once
#include "Platform/Linux/os/bounded_queue.hpp"
#include "Platform/Linux/os/fd.hpp"
#include "RTE/ports.hpp"
#include <atomic>
#include <thread>
#include <variant>

namespace cp::host {
enum class LogModule { can, storage, communication, scheduler, count };
enum class AuditAction { routes, key, certificate_request };

class FaultLog {
	struct Entry {
		Millis ms;
		std::variant<Fault, AuditAction, LogModule> event;
		bool state;
		std::uint64_t value = 0;
	};
	struct Limit {
		bool active = false;
		Millis next = 0;
		std::uint64_t value = 0;
	};
	std::array<Limit, static_cast<std::size_t>(LogModule::count)> limits{};
	std::uint64_t suppressed = 0;
	Fd directory;
	BoundedQueue<Entry, 64> queue;
	std::atomic<std::uint64_t> dropped{};
	std::jthread writer;
	bool write_entry(const Entry &entry) const;
public:
	explicit FaultLog(const char *folder);
	~FaultLog();
	void observe(Millis ms, LogModule module, bool degraded, std::uint64_t value);
	std::uint64_t limited() const { return suppressed; }
	void audit(Millis ms, AuditAction action, bool accepted);
	void post(Millis ms, Fault fault, bool active);
	std::size_t peak() const { return queue.peak(); }
	std::uint64_t lost() const { return dropped.load(); }
};
}
