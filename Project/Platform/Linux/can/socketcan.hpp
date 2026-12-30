#pragma once
#include "BSW/Communication/types.hpp"
#include "BSW/Communication/cansm.hpp"
#include <variant>

namespace cp::host {
using CanInput = std::variant<bsw::Frame, bsw::BusEvent>;
void bind_can(int fd, const char *name, bool tx);
std::optional<CanInput> read_can(int fd, bool isotp);
bool write_can(int fd, const bsw::Frame &frame);
}
