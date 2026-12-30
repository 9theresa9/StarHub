#pragma once

namespace cp::host {
class Fd {
	int fd;
public:
	explicit Fd(int value);
	~Fd();
	Fd(const Fd &) = delete;
	Fd &operator=(const Fd &) = delete;
	int get() const { return fd; }
};
void check(int rc);
}
