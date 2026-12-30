#pragma once
#include "Platform/Linux/os/fd.hpp"
#include <optional>
#include <string_view>

namespace cp::host {
void bind_local(int fd, std::string_view name);
bool accept_controller(int server, std::optional<Fd> &peer);
bool send_packet(int fd, std::string_view message);
}
