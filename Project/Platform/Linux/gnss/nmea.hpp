#pragma once
#include "RTE/ports.hpp"
#include <string_view>

namespace cp::host {
std::optional<Position> parse_rmc(std::string_view sentence);
}
