#pragma once
#include "BSW/Diagnostics/dem.hpp"
#include <string>
#include <string_view>

namespace cp::bsw {
struct Dcm {
	static std::string diagnostic(std::string_view pdu, const Dem &dem);
};
}
