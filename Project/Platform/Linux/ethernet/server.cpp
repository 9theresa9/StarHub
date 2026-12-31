#include "Platform/Linux/ethernet/server.hpp"
#include "Platform/Linux/storage/files.hpp"
#include "RTE/ethernet.hpp"
#include <cerrno>
#include <sys/epoll.h>
#include <cstring>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sstream>
#include <stdexcept>
#include <sys/socket.h>
#include <utility>

namespace cp::host {
/** @brief 判断非阻塞读写是否应留待下次就绪。
 * @return 暂时不可用或被信号中断时返回真
 */
static bool retry()
{
	return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR;
}

/** @brief 装配单连接监听端点。
 * @param[in] port TCP 监听端口
 * @param[in] poller 事件集合
 * @param[in] config 本地地址及 VLAN 约束
 * @param[in] factory 每次接入创建全新协议状态与随机挑战
 */
template<class SessionType>
Endpoint<SessionType>::Endpoint(std::uint16_t port, int poller, const EthernetConfig &config,
				    std::function<SessionType()> factory)
	: ep(poller), listener(socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0)), create(std::move(factory))
{
	const int enable = 1;
	check(setsockopt(listener.get(), SOL_SOCKET, SO_REUSEADDR, &enable, sizeof(enable)));
	check(setsockopt(listener.get(), IPPROTO_TCP, TCP_NODELAY, &enable, sizeof(enable)));
	bind_endpoint(listener.get(), port, config, false);
	check(listen(listener.get(), 2));
	watch(ep, listener.get());
}

/** @brief 释放连接和协议状态，重新接收连接。 */
template<class SessionType>
void Endpoint<SessionType>::close()
{
	if (client) {
		client.reset();
		watch(ep, listener.get());
	}
}

/** @brief 每次尝试一次写入，短写时只订阅可写事件。
 * @param[in] resumed 是否由可写通知再次调度
 */
template<class SessionType>
void Endpoint<SessionType>::flush(bool resumed)
{
	auto &c = *client;
	const auto n = send(c.socket.get(), c.output.data() + c.sent, c.pending - c.sent, MSG_NOSIGNAL);
	if (!n || (n < 0 && !retry())) {
		close();
		return;
	}
	if (n > 0) {
		c.sent += static_cast<std::size_t>(n);
	}
	if (c.sent < c.pending) {
		watch(ep, c.socket.get(), true, true);
	} else {
		c.pending = 0;
		c.sent = 0;
		if (resumed) {
			watch(ep, c.socket.get(), true);
		}
	}
}

/** @brief 每次消费有限批次的完整报文，保留尾部半帧。
 * @param[in] rt 只读时间和电源端口
 * @param[in] ready 就绪描述符
 * @param[in] handle 当前端点的协议处理器
 */
template<class SessionType>
template<class Handler>
void Endpoint<SessionType>::cycle(const EthernetPort &rt, int ready, Handler handle)
{
	const auto now = rt.time_ms();
	constexpr Millis timeout = 5000;
	if (client && (!rt.awake() || now >= client->deadline)) {
		timeouts += now >= client->deadline ? 1U : 0U;
		close();
		return;
	}
	if (!client && ready == listener.get()) {
		const auto fd = accept4(ready, nullptr, nullptr, SOCK_NONBLOCK | SOCK_CLOEXEC);
		if (fd >= 0) {
			client.emplace(fd, now + timeout, create);
			check(epoll_ctl(ep, EPOLL_CTL_DEL, ready, nullptr));
			if (rt.awake()) {
				watch(ep, fd);
			} else {
				close();
			}
		}
		return;
	}
	if (!client || ready != client->socket.get()) {
		return;
	}
	auto &c = *client;
	if (c.pending) {
		flush(true);
		return;
	}
	const auto room = std::min(batch * 8, c.input.size() - c.used);
	const auto n = recv(ready, c.input.data() + c.used, room, 0);
	if (n <= 0) {
		if (!n || !retry()) {
			close();
		}
		return;
	}
	c.used += static_cast<std::size_t>(n);
	bsw::View input(c.input.data(), c.used);
	std::size_t count = 0;
	bool invalid = false;
	while (input.size() >= 8) {
		const auto size = bsw::read_be(input.subspan(4, 4));
		if (size > c.input.size() - 8) {
			++oversize;
			invalid = true;
			break;
		}
		const auto length = 8 + static_cast<std::size_t>(size);
		if (input.size() < length) {
			break;
		}
		bsw::Writer out(bsw::Buffer(c.output).subspan(c.pending, max_reply));
		handle(c.session, out, input.first(length));
		c.pending += out.data().size();
		input = input.subspan(length);
		++count;
	}
	if (count) {
		frames += count;
		batches += count > 1 ? 1U : 0U;
		c.deadline = now + timeout;
		c.used = input.size();
		if (c.used) {
			std::memmove(c.input.data(), input.data(), c.used);
		}
	}
	if (c.pending) {
		flush(false);
	}
	if (invalid) {
		close();
	}
}

/** @brief 按启用项创建独立的快照、发现与诊断端点。
 * @param[in] config 服务地址和端口
 * @param[in] check_key 用于拒绝与存储重复的候选密钥
 * @param[in] poller 平台事件集合
 */
EthernetServer::EthernetServer(const EthernetConfig &config, KeyConflict check_key, int poller)
	: conflict(std::move(check_key)), path(config.secret)
{
	if (config.someip) {
		auto candidate = std::make_unique<bsw::Key>();
		load_secret(path.c_str(), candidate->bytes());
		if (!install(std::move(candidate))) {
			throw std::runtime_error("SecOC key unavailable");
		}
		someip.emplace(config.someip, poller, config,
			[id = config.service_id, rx = config.request_id, tx = config.response_id] {
				return bsw::SomeIp(id, rx, tx);
			});
		if (config.sd) {
			discovery.emplace(config, poller);
		}
	}
	if (config.doip) {
		doip.emplace(config.doip, poller, EthernetConfig{}, [source = config.tester, target = config.entity] {
			return bsw::DoIP(source, target);
		});
	}
}

/** @brief 在事件线程替换已读取的密钥并关闭旧认证连接。
 * @param[in] candidate 后台线程移交的独占密钥
 * @return 候选合法且与存储密钥独立时返回真
 */
bool EthernetServer::install(std::unique_ptr<bsw::Key> candidate)
{
	if (path.empty() || !candidate || conflict(*candidate) || !keys.install(std::move(candidate))) {
		return false;
	}
	if (someip) {
		someip->close();
	}
	return true;
}

/** @brief 驱动已启用端点并清理过期会话。
 * @param[in] rt 只读运行时端口
 * @param[in] ready 本轮就绪描述符
 */
void EthernetServer::cycle(const EthernetPort &rt, int ready)
{
	if (discovery) {
		discovery->cycle(ready, rt.awake(), rt.time_ms());
	}
	if (someip) {
		someip->cycle(rt, ready, [&](bsw::SomeIp &session, bsw::Writer &out, bsw::View frame) {
			session.request(out, frame, keys.current(), rt.snapshot(), stats);
		});
	}
	if (doip) {
		doip->cycle(rt, ready, [&](bsw::DoIP &session, bsw::Writer &out, bsw::View frame) {
			rt.diagnostic_ip(session, out, frame);
		});
	}
}

/** @brief 汇总协议和 TCP 端点计数。
 * @return ETH 状态行
 */
std::string EthernetServer::status() const
{
	std::ostringstream row;
	row << "ETH someip=" << bool(someip) << " doip=" << bool(doip) << " key_version=" << keys.version()
	    << " served=" << stats.served << " invalid=" << stats.invalid << " auth=" << stats.auth
	    << " replay=" << stats.replay << " crc=" << stats.crc << " repeat=" << stats.repeat
	    << " sequence=" << stats.sequence << " gaps=" << stats.gaps;
	row << " sd=" << bool(discovery) << " offers=" << (discovery ? discovery->offers : 0)
	    << " sd_drops=" << (discovery ? discovery->drops : 0)
	    << " subscribed=" << (discovery && discovery->subscribed())
	    << " heartbeats=" << (discovery ? discovery->heartbeats : 0);
	auto transport = [&](const auto &endpoint, const char *name) {
		if (endpoint) {
			row << " " << name << "_frames=" << endpoint->frames << " " << name << "_batches=" << endpoint->batches
			    << " " << name << "_timeouts=" << endpoint->timeouts << " " << name << "_oversize=" << endpoint->oversize;
		}
	};
	transport(someip, "someip");
	transport(doip, "doip");
	return row.str();
}
}
