#include "Platform/Linux/os/fd.hpp"
#include <cerrno>
#include <system_error>
#include <sys/epoll.h>
#include <unistd.h>

namespace cp::host {
/** @brief 接管成功创建的 Linux 描述符。
 * @param[in] value 系统调用返回值
 * @throws std::system_error 创建失败时保留 errno
 */
Fd::Fd(int value) : fd(value)
{
	if (value < 0) {
		throw std::system_error(errno, std::generic_category(), "Linux descriptor");
	}
}

/** @brief 描述符只由拥有者关闭一次。 */
Fd::~Fd()
{
	::close(fd);
}

/** @brief 设置水平触发兴趣，短写期间只监听可写事件。
 * @param[in] ep 事件集合
 * @param[in] fd 目标描述符
 * @param[in] modify 已注册时更新原有兴趣
 * @param[in] writable 为真时切换到可写事件
 */
void watch(int ep, int fd, bool modify, bool writable)
{
	epoll_event event{};
	event.events = writable ? EPOLLOUT : EPOLLIN;
	event.data.fd = fd;
	check(epoll_ctl(ep, modify ? EPOLL_CTL_MOD : EPOLL_CTL_ADD, fd, &event));
}

/** @brief 在资源装配边界传播系统调用失败。
 * @param[in] rc 系统调用返回值
 * @throws std::system_error 返回负值时抛出
 */
void check(int rc)
{
	if (rc < 0) {
		throw std::system_error(errno, std::generic_category());
	}
}
}
