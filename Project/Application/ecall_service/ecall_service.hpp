#pragma once
#include "RTE/ports.hpp"

namespace cp::asw {
struct Emergency {
	bool pending = false;
	std::uint64_t count = 0;
	void trigger(Outputs &out);
};
}
