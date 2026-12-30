#pragma once
#include "BSW/Communication/types.hpp"

namespace cp::bsw {
struct CanIf {
	static bool accepts(const Frame &frame);
};
}
