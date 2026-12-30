#include "Platform/Linux/os/supervision.hpp"
#include "Platform/Linux/os/settings.hpp"
#include "Platform/Linux/os/fd.hpp"
#include <algorithm>
#include <sched.h>
#include <sys/timerfd.h>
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

static constexpr auto period = std::chrono::milliseconds(50);

/** @brief 工作线程创建后仅调整当前事件线程。请求无法满足时不发布 READY。 */
void Supervisor::configure(const Settings &settings, int timer)
{
	if (settings.cpu) {
		cpu_set_t allowed;
		check(sched_getaffinity(0, sizeof(allowed), &allowed));
		const auto cpu = *settings.cpu;
		if (cpu >= CPU_SETSIZE || !CPU_ISSET(cpu, &allowed)) {
			throw std::invalid_argument("CPU outside process affinity mask");
		}
		CPU_ZERO(&allowed);
		CPU_SET(cpu, &allowed);
		check(sched_setaffinity(0, sizeof(allowed), &allowed));
	}
	if (settings.rr_priority) {
		sched_param policy{};
		policy.sched_priority = static_cast<int>(*settings.rr_priority);
		check(sched_setscheduler(0, SCHED_RR, &policy));
	}
	constexpr timespec interval_spec{0, std::chrono::duration_cast<std::chrono::nanoseconds>(period).count()};
	const itimerspec spec{interval_spec, interval_spec};
	deadline = Clock::now() + period;
	check(timerfd_settime(timer, 0, &spec, nullptr));
}

/** @brief 记录最早未处理到期点的延迟。合并唤醒只计一次调度，累计丢失节拍。 */
void Supervisor::sample(std::uint64_t ticks)
{
	const auto delay = std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - deadline);
	late_us = std::max<std::int64_t>(0, delay.count());
	peak_us = std::max(peak_us, late_us);
	skipped += ticks - 1;
	deadline += period * static_cast<std::int64_t>(ticks);
}

std::string Supervisor::status() const
{
	sched_param policy{};
	check(sched_getparam(0, &policy));
	std::ostringstream row;
	row << "SCHED cpu=" << sched_getcpu() << " policy=" << sched_getscheduler(0)
	    << " priority=" << policy.sched_priority << " late_us=" << late_us
	    << " peak_us=" << peak_us << " skipped=" << skipped;
	return row.str();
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
