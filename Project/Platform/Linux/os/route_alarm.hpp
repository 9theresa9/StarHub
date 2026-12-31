#pragma once
#include "Platform/Linux/os/fd.hpp"
#include "RTE/ports.hpp"
#include <cerrno>
#include <chrono>
#include <stdexcept>
#include <sys/timerfd.h>
#include <unistd.h>

namespace cp::host {
/** @brief 单调时钟上的路由专用一次性定时器，与业务监督节拍分离。 */
class RouteAlarm {
	using Clock = std::chrono::steady_clock;
	Fd timer;
	const Clock::time_point origin;
	Millis armed = UINT64_MAX;
public:
	/** @brief 绑定事件循环的时间原点。
	 * @param[in] ep 事件集合
	 * @param[in] start 路由毫秒零点
	 */
	RouteAlarm(int ep, Clock::time_point start)
		: timer(timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC)), origin(start)
	{
		watch(ep, timer.get());
	}

	/** @brief 把 Linux 单调时钟转换为两个入口共用的业务时间。
	 * @param[in] point 事件开始时刻
	 * @return 启动后完整毫秒数
	 */
	Millis elapsed(Clock::time_point point) const
	{
		return static_cast<Millis>(std::chrono::duration_cast<std::chrono::milliseconds>(point - origin).count());
	}

	/** @brief 给出同一批帧可共用当前时间的上界。
	 * @param[in] now 当前单调毫秒
	 * @return 下一毫秒边界
	 */
	Clock::time_point boundary(Millis now) const
	{
		return origin + std::chrono::milliseconds(now + 1);
	}

	/** @brief 仅在最近期限变化时修改内核定时器。
	 * @param[in] deadline 从零点起的毫秒数，最大值撤销唤醒
	 */
	void arm(Millis deadline)
	{
		if (deadline == armed) {
			return;
		}
		itimerspec spec{};
		if (deadline != UINT64_MAX) {
			const auto when = origin.time_since_epoch() + std::chrono::milliseconds(deadline);
			const auto seconds = std::chrono::duration_cast<std::chrono::seconds>(when);
			spec.it_value.tv_sec = seconds.count();
			spec.it_value.tv_nsec = std::chrono::duration_cast<std::chrono::nanoseconds>(when - seconds).count();
		}
		check(timerfd_settime(timer.get(), TFD_TIMER_ABSTIME, &spec, nullptr));
		armed = deadline;
	}

	/** @brief 允许同批次其他事件先重设期限后留下的过时通知。
	 * @param[in] fd 本次就绪描述符
	 * @return 属于此定时器时为真
	 */
	bool consume(int fd)
	{
		if (fd != timer.get()) {
			return false;
		}
		std::uint64_t ticks = 0;
		const auto bytes = read(fd, &ticks, sizeof(ticks));
		if (bytes == sizeof(ticks)) {
			armed = UINT64_MAX;
		} else if (bytes >= 0 || (errno != EAGAIN && errno != EINTR)) {
			throw std::runtime_error("route timer read failed");
		}
		return true;
	}
};
}
