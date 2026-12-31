#include "Platform/Linux/os/supervision.hpp"
#include "Platform/Linux/os/settings.hpp"
#include "Platform/Linux/os/fd.hpp"
#include "Config/schedule.hpp"
#include <algorithm>
#include <fstream>
#include <dirent.h>
#include <fcntl.h>
#include <linux/ptp_clock.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <ctime>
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
/** @brief 读取外部看门狗周期，拒绝不足一秒的配置。 */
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

/** @brief 在工作线程启动后仅配置当前线程，并启动周期定时器。
 * @param[in] settings CPU 与实时优先级配置
 * @param[in] timer 单调时钟描述符
 */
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
	period = settings.tick;
	const timespec interval_spec{0, std::chrono::duration_cast<std::chrono::nanoseconds>(period).count()};
	const itimerspec spec{interval_spec, interval_spec};
	deadline = Clock::now() + period;
	check(timerfd_settime(timer, 0, &spec, nullptr));
}

/** @brief 以最早未处理的期限测量唤醒延迟。
 * @param[in] ticks 本次读出的到期次数，合并节拍计入 skipped
 */
void Supervisor::sample(std::uint64_t ticks)
{
	const auto delay = std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - deadline);
	late_us = std::max<std::int64_t>(0, delay.count());
	peak_us = std::max(peak_us, late_us);
	skipped += ticks - 1;
	deadline += period * static_cast<std::int64_t>(ticks);
}

/** @brief 读取事件线程实际调度参数。
 * @return 包含微秒延迟和错过节拍数的状态行
 */
std::string Supervisor::status() const
{
	sched_param policy{};
	check(sched_getparam(0, &policy));
	std::ostringstream row;
	row << "SCHED cpu=" << sched_getcpu() << " policy=" << sched_getscheduler(0)
	    << " priority=" << policy.sched_priority << " late_us=" << late_us
	    << " peak_us=" << peak_us << " skipped=" << skipped << " tick_ms=" << period.count();
	return row.str();
}

/** @brief 启动装配成功后向外部监督器报告就绪。 */
void Supervisor::ready()
{
	const int result = sd_notify(0, "READY=1");
	if (interval.count() && result <= 0) {
		throw std::runtime_error("watchdog notification unavailable");
	}
	last = Clock::now();
}

/** @brief 只有调度正常且持久化未超时才允许更新外部看门狗。
 * @param[in] healthy 本次调度和后台存储的综合健康状态
 */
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

/** @brief 停止接收时通知外部监督器。 */
void Supervisor::stopping()
{
	sd_notify(0, "STOPPING=1");
}

/** @brief 从内核采样系统时钟和硬件时钟，选择时间窗口最短的一组。
 * @param[in] index 只允许启动配置指定的 PTP 设备编号
 * @return PHC 相对 CLOCK_REALTIME 的原始差值与采样窗口，均为纳秒
 * @note 不修改任一时钟。时钟差包含时间尺度差异，不能直接断言已同步。
 */
static std::string phc_sample(unsigned index)
{
	const auto path = "/dev/ptp" + std::to_string(index);
	const int raw = open(path.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
	if (raw < 0) {
		return " phc=unavailable";
	}
	Fd device(raw);
	struct stat info{};
	ptp_sys_offset_extended samples{};
	samples.n_samples = 3;
	if (fstat(raw, &info) || !S_ISCHR(info.st_mode) || ioctl(raw, PTP_SYS_OFFSET_EXTENDED, &samples) < 0 ||
	    samples.n_samples != 3) {
		return " phc=unsupported";
	}
	auto timestamp = [](const ptp_clock_time &value) -> std::int64_t {
		if (value.sec < 0 || value.sec > 9000000000LL || value.nsec >= 1000000000U) {
			return -1;
		}
		return static_cast<std::int64_t>(value.sec) * 1000000000 + value.nsec;
	};
	std::int64_t best = INT64_MAX, offset = 0;
	for (unsigned i = 0; i < samples.n_samples; ++i) {
		const auto first = timestamp(samples.ts[i][0]);
		const auto hardware = timestamp(samples.ts[i][1]);
		const auto last = timestamp(samples.ts[i][2]);
		if (first >= 0 && hardware >= 0 && last >= first && last - first < best) {
			best = last - first;
			offset = hardware - (first + best / 2);
		}
	}
	if (best == INT64_MAX) {
		return " phc=invalid";
	}
	return " phc=sampled phc_minus_realtime_ns=" + std::to_string(offset) + " phc_span_ns=" + std::to_string(best);
}

/** @brief 采样进程和工作目录资源。
 * @param[in] phc 可选的 PTP 设备编号
 * @return 可读取的 CPU 微秒、峰值内存和剩余磁盘 KiB
 * @note 文件系统查询在常驻模式下交给维护线程
 */
std::string resources(std::optional<unsigned> phc)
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
	timespec before{}, wall{}, tai{}, after{};
	if (!clock_gettime(CLOCK_MONOTONIC, &before) && !clock_gettime(CLOCK_REALTIME, &wall) &&
	    !clock_gettime(CLOCK_TAI, &tai) && !clock_gettime(CLOCK_MONOTONIC, &after)) {
		const auto ns = [](timespec time) {
			return static_cast<std::int64_t>(time.tv_sec) * 1000000000 + time.tv_nsec;
		};
		row << " mono_ns=" << ns(before) << " realtime_ns=" << ns(wall)
		    << " tai_ns=" << ns(tai) << " sample_span_ns=" << ns(after) - ns(before);
	}
	std::ifstream status("/proc/self/status");
	std::string field;
	while (std::getline(status, field)) {
		if (field.starts_with("Threads:") || field.starts_with("VmRSS:")) {
			std::istringstream value(field.substr(field.find(':') + 1));
			unsigned long amount = 0;
			if (value >> amount) {
				row << (field.starts_with("Threads:") ? " threads=" : " rss_kib=") << amount;
			}
		}
	}
	status.close();
	if (auto *directory = opendir("/proc/self/fd")) {
		unsigned count = 0;
		while (const auto *item = readdir(directory)) {
			if (item->d_name[0] != '.') {
				++count;
			}
		}
		closedir(directory);
		row << " open_fds=" << (count ? count - 1 : 0);
	}
	if (phc) {
		row << phc_sample(*phc);
	}
	if (statvfs(".", &fs) == 0) {
		row << " cwd_free_kib=" << fs.f_bavail * fs.f_frsize / 1024;
	}
	return row.str();
}
}
