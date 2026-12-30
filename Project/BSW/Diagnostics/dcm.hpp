#pragma once
#include "BSW/Diagnostics/dem.hpp"
#include <string>
#include <string_view>

namespace cp::bsw {
class Dcm {
	unsigned session = 1;
	Millis expires = 0;
public:
	std::string diagnostic(std::string_view pdu, const Dem &dem, Millis now);
};
}
