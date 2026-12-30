#pragma once
#include <cstdint>

namespace cp { class Runtime; }
namespace cp::host {
constexpr std::uint32_t tp_request = 0x7E0, tp_response = 0x7E8;
void bind_isotp(int fd);
bool dispatch_isotp(int fd, Runtime &runtime);
}
