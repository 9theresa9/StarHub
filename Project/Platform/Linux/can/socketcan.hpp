#pragma once
#include "BSW/Communication/types.hpp"

namespace cp::host {
void bind_can(int fd, const char *name, bool tx);
std::optional<bsw::Frame> read_can(int fd);
bool write_can(int fd, const bsw::Frame &frame);
}
