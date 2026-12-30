#include "Platform/Linux/os/fd.hpp"
#include <cerrno>
#include <system_error>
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

void check(int rc)
{
	if (rc < 0) {
		throw std::system_error(errno, std::generic_category());
	}
}
}
