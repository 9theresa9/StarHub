#include "Platform/Linux/os/fd.hpp"
#include <cerrno>
#include <system_error>
#include <sys/epoll.h>
#include <unistd.h>

namespace cp::host {
Fd::Fd(int value) : fd(value)
{
	if (value < 0) {
		throw std::system_error(errno, std::generic_category(), "Linux descriptor");
	}
}

Fd::~Fd()
{
	::close(fd);
}

void watch(int ep, int fd, bool modify, bool writable)
{
	epoll_event event{};
	event.events = writable ? EPOLLOUT : EPOLLIN;
	event.data.fd = fd;
	check(epoll_ctl(ep, modify ? EPOLL_CTL_MOD : EPOLL_CTL_ADD, fd, &event));
}

void check(int rc)
{
	if (rc < 0) {
		throw std::system_error(errno, std::generic_category());
	}
}
}
