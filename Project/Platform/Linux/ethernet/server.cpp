#include "Platform/Linux/ethernet/server.hpp"
#include "Platform/Linux/storage/checkpoint.hpp"
#include "Platform/Linux/storage/files.hpp"
#include "RTE/runtime.hpp"
#include <cerrno>
#include <sys/epoll.h>
#include <netinet/in.h>
#include <sstream>
#include <stdexcept>
#include <sys/socket.h>
#include <utility>

namespace cp::host {
static bool retry()
{
	return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR;
}

template<class SessionType>
Endpoint<SessionType>::Endpoint(std::uint16_t port, int poller)
	: ep(poller), listener(socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0))
{
	const int enable = 1;
	check(setsockopt(listener.get(), SOL_SOCKET, SO_REUSEADDR, &enable, sizeof(enable)));
	sockaddr_in address{};
	address.sin_family = AF_INET;
	address.sin_port = htons(port);
	address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	check(bind(listener.get(), reinterpret_cast<const sockaddr *>(&address), sizeof(address)));
	check(listen(listener.get(), 2));
	watch(ep, listener.get());
}

template<class SessionType>
void Endpoint<SessionType>::close()
{
	if (client) {
		client.reset();
		watch(ep, listener.get());
	}
}

template<class SessionType>
void Endpoint<SessionType>::flush(bool resumed)
{
	auto &c = *client;
	const auto n = send(c.socket.get(), c.output.data() + c.sent, c.output.size() - c.sent, MSG_NOSIGNAL);
	if (!n || (n < 0 && !retry())) {
		close();
		return;
	}
	if (n > 0) {
		c.sent += static_cast<std::size_t>(n);
	}
	if (c.sent < c.output.size()) {
		watch(ep, c.socket.get(), true, true);
	} else {
		c.output.clear();
		c.sent = 0;
		if (resumed) {
			watch(ep, c.socket.get(), true);
		}
	}
}

/** @brief 每次就绪最多处理一帧。只读取当前帧，粘包留在内核中等待下一次通知。 */
template<class SessionType>
template<class Handler>
void Endpoint<SessionType>::cycle(const Runtime &rt, int ready, Handler handle)
{
	const auto now = rt.time_ms();
	constexpr Millis timeout = 5000;
	if (client && (!rt.awake() || now >= client->deadline)) {
		close();
		return;
	}
	if (!client && ready == listener.get()) {
		const auto fd = accept4(ready, nullptr, nullptr, SOCK_NONBLOCK | SOCK_CLOEXEC);
		if (fd >= 0) {
			client.emplace(fd, now + timeout);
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
	if (!c.output.empty()) {
		flush(true);
		return;
	}
	auto receive = [&](std::size_t end) {
		if (c.used == end) {
			return true;
		}
		const auto n = recv(ready, c.input.data() + c.used, end - c.used, 0);
		if (n <= 0) {
			if (!n || !retry()) {
				close();
			}
			return false;
		}
		c.used += static_cast<std::size_t>(n);
		return c.used == end;
	};
	if (c.used < 8 && !receive(8)) {
		return;
	}
	const auto size = bsw::read_be(bsw::View(c.input).subspan(4, 4));
	if (size > c.input.size() - 8) {
		close();
		return;
	}
	if (receive(8 + static_cast<std::size_t>(size))) {
		c.output = handle(c.session, bsw::View(c.input).first(c.used));
		c.used = 0;
		c.deadline = now + timeout;
		if (!c.output.empty()) {
			flush(false);
		}
	}
}

EthernetServer::EthernetServer(const EthernetConfig &config, const Storage &state, int poller)
	: storage(state), path(config.secret)
{
	if (config.someip) {
		if (!reload()) {
			throw std::runtime_error("SecOC key unavailable");
		}
		someip.emplace(config.someip, poller);
	}
	if (config.doip) {
		doip.emplace(config.doip, poller);
	}
}

bool EthernetServer::reload()
{
	if (path.empty()) {
		return false;
	}
	auto candidate = std::make_unique<bsw::Key>();
	try {
		load_secret(path.c_str(), candidate->bytes());
	} catch (const std::runtime_error &) {
		return false;
	}
	if (storage.uses_key(*candidate) || !keys.install(std::move(candidate))) {
		return false;
	}
	if (someip) {
		someip->close();
	}
	return true;
}

void EthernetServer::cycle(const Runtime &rt, int ready)
{
	if (someip) {
		someip->cycle(rt, ready, [&](bsw::SomeIp &session, bsw::View frame) {
			return session.request(frame, keys.current(), rt.snapshot(), stats);
		});
	}
	if (doip) {
		doip->cycle(rt, ready, [&](bsw::DoIP &session, bsw::View frame) {
			return rt.diagnostic_ip(session, frame);
		});
	}
}

std::string EthernetServer::status() const
{
	std::ostringstream row;
	row << "ETH someip=" << bool(someip) << " doip=" << bool(doip) << " key_version=" << keys.version()
	    << " served=" << stats.served << " invalid=" << stats.invalid << " auth=" << stats.auth
	    << " replay=" << stats.replay << " crc=" << stats.crc << " repeat=" << stats.repeat
	    << " sequence=" << stats.sequence << " gaps=" << stats.gaps;
	return row.str();
}
}
