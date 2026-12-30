#include "Platform/Linux/ipc/controller.hpp"
#include <cerrno>
#include <cstddef>
#include <cstring>
#include <stdexcept>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

namespace cp::host {
void bind_local(int fd, std::string_view name)
{
	sockaddr_un addr{};
	addr.sun_family = AF_UNIX;
	if (name.empty() || name.size() >= sizeof(addr.sun_path)) {
		throw std::runtime_error("invalid socket name");
	}
	std::memcpy(addr.sun_path + 1, name.data(), name.size());
	auto size = static_cast<socklen_t>(offsetof(sockaddr_un, sun_path) + 1 + name.size());
	check(bind(fd, reinterpret_cast<sockaddr *>(&addr), size));
	check(listen(fd, 4));
}

bool accept_controller(int server, std::optional<Fd> &peer)
{
	int client = accept4(server, nullptr, nullptr, SOCK_NONBLOCK | SOCK_CLOEXEC);
	if (client < 0 && (errno == EAGAIN || errno == EINTR)) {
		return false;
	}
	check(client);
	ucred credentials{};
	socklen_t n = sizeof(credentials);
	if (peer || getsockopt(client, SOL_SOCKET, SO_PEERCRED, &credentials, &n) ||
	    n != sizeof(credentials) || credentials.uid != geteuid()) {
		close(client);
		return false;
	}
	peer.emplace(client);
	return true;
}

bool send_packet(int fd, std::string_view message)
{
	return send(fd, message.data(), message.size(), MSG_NOSIGNAL | MSG_DONTWAIT) ==
	       static_cast<ssize_t>(message.size());
}
}
