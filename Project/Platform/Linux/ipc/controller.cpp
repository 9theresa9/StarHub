#include "Platform/Linux/ipc/controller.hpp"
#include <cerrno>
#include <cstddef>
#include <cstring>
#include <stdexcept>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

namespace cp::host {
/** @brief 在 Linux 抽象命名空间监听本机控制请求。
 * @param[in] fd 非阻塞顺序包套接字
 * @param[in] name 不包含前导零的套接字名称
 */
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

/** @brief 只接受同一有效用户的单个控制连接。
 * @param[in] server 监听描述符
 * @param[in,out] peer 当前控制连接的唯一拥有者
 * @return 已接管新连接时返回真
 */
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

/** @brief 单次发送完整控制包且不产生 SIGPIPE。
 * @param[in] fd 已连接套接字
 * @param[in] message 一条无换行符响应
 * @return 短写或拥塞返回假，调用方断开慢客户端
 */
bool send_packet(int fd, std::string_view message)
{
	return send(fd, message.data(), message.size(), MSG_NOSIGNAL | MSG_DONTWAIT) ==
	       static_cast<ssize_t>(message.size());
}
}
