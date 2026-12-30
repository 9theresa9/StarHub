#pragma once
#include "RTE/runtime.hpp"

namespace cp::host {
bool command(Runtime &rt, std::string_view line, bool live);
std::string render(const bsw::Frame &frame);
}
