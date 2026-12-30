#include "Platform/Linux/ethernet/server.hpp"
#include "Platform/Linux/storage/checkpoint.hpp"
#include "Platform/Linux/storage/files.hpp"
#include "RTE/runtime.hpp"
#include <cerrno>
#include <cstring>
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
Endpoint<SessionType>::Endpoint(std::uint16_t port)
	: listener(socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0))
{
	const int enable = 1;
	check(setsockopt(listener.get(), SOL_SOCKET, SO_REUSEADDR, &enable, sizeof(enable)));
	sockaddr_in address{};
	address.sin_family = AF_INET;
	address.sin_port = htons(port);
	address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	check(bind(listener.get(), reinterpret_cast<const sockaddr *>(&address), sizeof(address)));
	check(listen(listener.get(), 2));
}

template<class SessionType>
bool Endpoint<SessionType>::flush()
{
	auto &c = *client;
	if (c.output.empty()) {
		return true;
	}
	const auto count = send(c.socket.get(), c.output.data() + c.sent, c.output.size() - c.sent, MSG_NOSIGNAL);
	if (count <= 0) {
		if (!count || !retry()) {
			close();
		}
		return false;
	}
	c.sent += static_cast<std::size_t>(count);
	if (c.sent < c.output.size()) {
		return false;
	}
	c.sent = 0;
	c.output.clear();
	return true;
}

/** @brief 两个协议均为 8 字节前缀加大端长度指定的剩余内容。每轮最多处理一帧。 */
template<class SessionType>
template<class Handler>
void Endpoint<SessionType>::cycle(const Runtime &rt, Handler handle)
{
	const auto now = rt.time_ms();
	constexpr Millis timeout = 5000;
	if (client && (!rt.awake() || now >= client->deadline)) {
		close();
	}
	if (!client || !rt.awake()) {
		const auto fd = accept4(listener.get(), nullptr, nullptr, SOCK_NONBLOCK | SOCK_CLOEXEC);
		if (fd < 0) {
			return;
		}
		client.emplace(fd, now + timeout);
		if (!rt.awake()) {
			close();
			return;
		}
	}
	if (!flush()) {
		return;
	}
	auto &c = *client;
	auto complete = [&]() {
		if (c.used < 8) {
			return false;
		}
		const auto size = bsw::read_be(bsw::View(c.input).subspan(4, 4));
		return size > c.input.size() - 8 || size <= c.used - 8;
	};
	if (!complete()) {
		const auto n = recv(c.socket.get(), c.input.data() + c.used, c.input.size() - c.used, 0);
		if (n <= 0) {
			if (!n || !retry()) {
				close();
			}
			return;
		}
		c.used += static_cast<std::size_t>(n);
		if (!complete()) {
			return;
		}
	}
	const auto size = bsw::read_be(bsw::View(c.input).subspan(4, 4));
	if (size > c.input.size() - 8) {
		close();
		return;
	}
	const auto consumed = static_cast<std::size_t>(size) + 8;
	c.output = handle(c.session, bsw::View(c.input).first(consumed));
	c.used -= consumed;
	std::memmove(c.input.data(), c.input.data() + consumed, c.used);
	c.deadline = now + timeout;
	flush();
}

EthernetServer::EthernetServer(const EthernetConfig &config, const Storage &state)
	: storage(state), path(config.secret)
{
	if (config.someip) {
		if (!reload()) {
			throw std::runtime_error("SecOC key unavailable");
		}
		someip.emplace(config.someip);
	}
	if (config.doip) {
		doip.emplace(config.doip);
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

void EthernetServer::cycle(const Runtime &rt)
{
	if (someip) {
		someip->cycle(rt, [&](bsw::SomeIp &session, bsw::View frame) {
			return session.request(frame, keys.current(), rt.snapshot(), stats);
		});
	}
	if (doip) {
		doip->cycle(rt, [&](bsw::DoIP &session, bsw::View frame) {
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
