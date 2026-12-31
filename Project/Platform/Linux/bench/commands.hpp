#pragma once
#include "RTE/runtime.hpp"
#include "Platform/Linux/can/text.hpp"
#include <optional>

namespace cp::host {
std::optional<RunScope> command(Runtime &rt, std::string_view line, bool live);
}
