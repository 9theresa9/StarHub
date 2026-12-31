#include "RTE/session.hpp"
#include <utility>

namespace cp {
/** @brief 绑定实际传输，保留台架与真实会话的同一套状态机。
 * @param[in] needs_network 是否要求蜂窝链路就绪
 */
void SessionManager::enable(bool needs_network)
{
	transport_enabled = true;
	requires_network = needs_network;
}

/** @brief 断链时撤销尚未交给传输层的请求。
 * @param[in] up 当前链路状态
 * @param[in] now 单调时间，单位毫秒
 */
void SessionManager::link(bool up, Millis now)
{
	if (!up) {
		request_out.reset();
	}
	telematics.link(up, now);
}

/** @brief 只有匹配在途队头的业务确认才能出队。
 * @param[in] seq 被确认序号
 * @param[in,out] memory 单写者持有的持久队列
 * @param[in,out] out 故障与事件端口
 * @return 确认生效时返回真
 */
bool SessionManager::ack(std::uint64_t seq, bsw::NvM &memory, Outputs &out)
{
	if (memory.pending.empty() || memory.pending.front().seq != seq || !telematics.acknowledge(seq, out)) {
		return false;
	}
	memory.pop();
	return true;
}

/** @brief 落盘延迟可能跨过会话超时，发送前复查请求归属。
 * @param[in] request 已完成存储等待的请求
 * @return 会话阶段和在途序号仍匹配时返回真
 */
bool SessionManager::current(const SessionRequest &request) const
{
	if (request.kind == MessageKind::login) {
		return telematics.session == Session::login;
	}
	return telematics.session == Session::online &&
		(request.kind != MessageKind::upload || telematics.outstanding == request.sequence);
}

/** @brief 移交一次请求的所有权。
 * @return 未到发送时刻时返回空
 */
std::optional<SessionRequest> SessionManager::take()
{
	return std::exchange(request_out, std::nullopt);
}

/** @brief 调度登录、心跳与队头重传。
 * @param[in] now 单调时间，单位毫秒
 * @param[in] memory 当前队列视图
 * @param[in,out] out 类型化事件端口
 * @param[out] output 离线台架输出
 */
void SessionManager::run(Millis now, const bsw::NvM &memory, Outputs &out, std::vector<std::string> &output)
{
	std::optional<std::uint64_t> seq;
	if (!memory.pending.empty()) {
		seq = memory.pending.front().seq;
	}
	auto tx = telematics.run(now, seq, out);
	if (transport_enabled) {
		if (tx.login) {
			request_out = SessionRequest{MessageKind::login};
		} else if (tx.upload) {
			request_out = SessionRequest{MessageKind::upload, seq.value(), tx.retry, memory.pending.front().text};
		} else if (tx.heartbeat && !request_out) {
			request_out = SessionRequest{MessageKind::heartbeat};
		}
		return;
	}
	if (tx.login) {
		output.emplace_back("LOGIN");
	}
	if (tx.heartbeat) {
		output.emplace_back("HEARTBEAT");
	}
	if (tx.upload) {
		output.push_back("UPLOAD seq=" + std::to_string(seq.value()) +
			" retry=" + std::to_string(tx.retry) + " " + memory.pending.front().text);
	}
}
}
