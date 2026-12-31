#include "Platform/Linux/ipc/replies.hpp"
#include "Platform/Linux/ipc/controller.hpp"
#include <algorithm>
#include <sys/epoll.h>
#include <utility>

namespace cp::host {
/** @brief 丢弃旧连接的全部未送达回复，保留统计。 */
void Replies::reset()
{
	packets.clear();
	paused = false;
}

/** @brief 有未持久化的命令时暂停读取该控制端，不影响其他事件源。
 * @param[in] ep epoll 实例
 * @param[in] fd 当前控制连接
 * @param[in] messages 有序的事件与命令回复
 * @param[in] reply 本轮是否处理了控制命令
 * @param[in] ticket 本轮依赖的最小提交代号
 * @param[in] durable 已完成提交代号
 * @return 超限或短写返回假，调用方须断开并清空连接
 */
bool Replies::cycle(int ep, int fd, std::vector<std::string> messages, bool reply,
		    std::uint64_t ticket, std::uint64_t durable)
{
	if (messages.size() + packets.size() > 64) {
		++failures;
		return false;
	}
	for (auto &message : messages) {
		packets.push_back({ticket, std::move(message)});
	}
	peak = std::max(peak, packets.size());
	while (!packets.empty() && packets.front().ticket <= durable) {
		if (!send_packet(fd, packets.front().text)) {
			++failures;
			return false;
		}
		packets.pop_front();
	}
	if (!paused && reply && !packets.empty()) {
		check(epoll_ctl(ep, EPOLL_CTL_DEL, fd, nullptr));
		paused = true;
	} else if (paused && packets.empty()) {
		watch(ep, fd);
		paused = false;
	}
	return true;
}

/** @brief 提供应答队列峰值和发送错误。
 * @return METRICS 字段
 */
std::string Replies::status() const
{
	return " reply_peak=" + std::to_string(peak) + " reply_failures=" + std::to_string(failures);
}
}
