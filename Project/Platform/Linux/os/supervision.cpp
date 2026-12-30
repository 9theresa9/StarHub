#include "Platform/Linux/os/supervision.hpp"
#include <cstdint>
#include <sstream>
#include <stdexcept>
#include <sys/resource.h>
#include <sys/statvfs.h>

#if __has_include(<systemd/sd-daemon.h>)
#include <systemd/sd-daemon.h>
#else
extern "C" int sd_notify(int, const char *);
extern "C" int sd_watchdog_enabled(int, std::uint64_t *);
#endif

namespace cp::host {
Supervisor::Supervisor()
{
	std::uint64_t timeout = 0;
	const int enabled = sd_watchdog_enabled(0, &timeout);
	if (enabled < 0 || (enabled > 0 && timeout < 1000000)) {
		throw std::runtime_error("invalid watchdog timeout, minimum 1 s");
	}
	if (enabled > 0) {
		interval = std::chrono::microseconds(timeout / 3);
	}
}

void Supervisor::ready()
{
	const int result = sd_notify(0, "READY=1");
	if (interval.count() && result <= 0) {
		throw std::runtime_error("watchdog notification unavailable");
	}
	last = Clock::now();
}

/** @brief 只有事件循环完成调度、存储和响应后才允许更新外部看门狗。 */
void Supervisor::complete(bool healthy)
{
	const auto now = Clock::now();
	if (healthy && interval.count() && now - last >= interval) {
		if (sd_notify(0, "WATCHDOG=1") <= 0) {
			throw std::runtime_error("watchdog notification failed");
		}
		last = now;
	}
}

void Supervisor::stopping()
{
	sd_notify(0, "STOPPING=1");
}

std::string resources()
{
	struct rusage usage{};
	struct statvfs fs{};
	std::ostringstream row;
	row << "RESOURCES";
	if (getrusage(RUSAGE_SELF, &usage) == 0) {
		auto micros = [](timeval t) { return static_cast<std::int64_t>(t.tv_sec) * 1000000 + t.tv_usec; };
		row << " cpu_us=" << micros(usage.ru_utime) + micros(usage.ru_stime)
		    << " peak_rss_kib=" << usage.ru_maxrss;
	}
	if (statvfs(".", &fs) == 0) {
		row << " cwd_free_kib=" << fs.f_bavail * fs.f_frsize / 1024;
	}
	return row.str();
}
}
