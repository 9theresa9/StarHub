#pragma once
#include <cstddef>
#include <span>
#include <string>

namespace cp::host {
std::string load_file(const char *name, std::size_t limit);
void load_secret(const char *name, std::span<unsigned char> destination);
}
