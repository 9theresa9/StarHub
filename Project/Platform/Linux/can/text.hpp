#pragma once
#include "BSW/Communication/types.hpp"
#include <string>

namespace cp::host {
std::string render(const bsw::Frame &frame);
std::optional<bsw::Frame> parse_frame(char bus, std::string_view raw);
}
