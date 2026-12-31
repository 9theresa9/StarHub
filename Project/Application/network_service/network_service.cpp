#include "Application/network_service/network_service.hpp"
#include <algorithm>

namespace cp::asw {
/** @brief 关闭本轮拨号并按指数退避安排重试。
 * @param[in] now 失败时刻，单调毫秒
 */
void Network::retry(Millis now)
{
	++failures;
	dialing = connected = false;
	next = now + backoff;
	backoff = std::min<Millis>(60000, backoff * 2);
}

/** @brief 更新接入质量，已连接承载丢失时触发退避。
 * @param[in] report 调制解调器报告
 * @param[in] now 观测时刻，单调毫秒
 */
void Network::observe(Radio report, Millis now)
{
	if (!simulated) {
		expires = now + 6000;
	}
	radio = report;
	if (radio.signal >= 0) {
		weak = radio.signal < (weak ? 25 : 15);
	} else {
		weak = false;
	}
	if (connected && !radio.bearer) {
		retry(now);
	}
}

/** @brief 执行承载超时、休眠隔离与拨号调度。
 * @param[in] now 单调毫秒
 * @param[in] awake 整机通信许可
 */
void Network::run(Millis now, bool awake)
{
	suspended = !awake;
	if (!awake || (!simulated && now >= expires)) {
		radio = {};
		weak = false;
	}
	if (!awake) {
		connected = dialing = false;
		next = 0;
		return;
	}
	if (radio.access != Access::lte && radio.access != Access::nr) {
		if (connected || dialing) {
			retry(now);
		}
		return;
	}
	if (radio.bearer) {
		connected = true;
		dialing = false;
		next = 0;
		backoff = 1000;
		return;
	}
	if (dialing && (radio.failed || now >= deadline)) {
		retry(now);
		radio.failed = false;
	}
	if (!dialing && !weak && now >= next) {
		++attempts;
		dialing = true;
		deadline = now + 30000;
	}
}

/** @brief 查询蜂窝接入状态，供监控读取。
 * @return 生命周期静态的状态名称
 */
std::string_view Network::state() const
{
	if (!enabled) {
		return "DISABLED";
	}
	if (suspended) {
		return "SLEEP";
	}
	switch (radio.access) {
		case Access::offline:
		{
			return "UNAVAILABLE";
		}

		case Access::absent:
		{
			return "NO_SIM";
		}

		case Access::locked:
		{
			return "LOCKED";
		}

		case Access::searching:
		{
			return "SEARCHING";
		}

		case Access::occupied:
		{
			return "BUSY";
		}

		default:
		{
			break;
		}
	}
	if (connected) {
		return weak ? "DEGRADED" : "ONLINE";
	}
	return dialing ? "DIALING" : weak ? "WEAK" : "BACKOFF";
}
}
