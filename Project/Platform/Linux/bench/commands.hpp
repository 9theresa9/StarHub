#pragma once
#include "RTE/runtime.hpp"
#include "Platform/Linux/can/text.hpp"

namespace cp::host {
bool command(Runtime &rt, std::string_view line, bool live);
}
