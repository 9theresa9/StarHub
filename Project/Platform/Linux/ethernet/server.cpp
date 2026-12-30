#include "Platform/Linux/ethernet/server.hpp"
#include "Platform/Linux/storage/checkpoint.hpp"
#include "Platform/Linux/storage/files.hpp"
#include "RTE/runtime.hpp"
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
static bool retry()
{
	return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR;
}

template<class SessionType>
Endpoint<SessionType>::Endpoint(std::uint16_t port, int poller, const EthernetConfig &config)
	: ep(poller), listener(socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0))
{
	const int enable = 1;
	check(setsockopt(listener.get(), SOL_SOCKET, SO_REUSEADDR, &enable, sizeof(enable)));
	check(setsockopt(listener.get(), IPPROTO_TCP, TCP_NODELAY, &enable, sizeof(enable)));
	bind_endpoint(listener.get(), port, config, false);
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

/** @brief 一次读入并顺序处理有限数量的帧，短写期间仅监听可写事件。 */
template<class SessionType>
template<class Handler>
void Endpoint<SessionType>::cycle(const Runtime &rt, int ready, Handler handle)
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

EthernetServer::EthernetServer(const EthernetConfig &config, const Storage &state, int poller)
	: storage(state), path(config.secret)
{
	if (config.someip) {
		if (!reload()) {
			throw std::runtime_error("SecOC key unavailable");
		}
		someip.emplace(config.someip, poller, config);
		if (config.sd) {
			discovery.emplace(config, poller);
		}
	}
	if (config.doip) {
		doip.emplace(config.doip, poller, EthernetConfig{});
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
	if (discovery) {
		discovery->receive(ready, rt.awake());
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

std::string EthernetServer::status() const
{
	std::ostringstream row;
	row << "ETH someip=" << bool(someip) << " doip=" << bool(doip) << " key_version=" << keys.version()
	    << " served=" << stats.served << " invalid=" << stats.invalid << " auth=" << stats.auth
	    << " replay=" << stats.replay << " crc=" << stats.crc << " repeat=" << stats.repeat
	    << " sequence=" << stats.sequence << " gaps=" << stats.gaps;
	row << " sd=" << bool(discovery) << " offers=" << (discovery ? discovery->offers : 0)
	    << " sd_drops=" << (discovery ? discovery->drops : 0);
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
