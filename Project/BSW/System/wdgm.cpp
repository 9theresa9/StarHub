#include "BSW/System/wdgm.hpp"
#include <algorithm>

namespace cp::bsw {
void WdgM::complete(Millis gap)
{
	++cycles;
	max_gap = std::max(gap, max_gap);
	if (gap > budget_ms) {
		++misses;
		overdue = true;
		healthy = 0;
	} else if (overdue && ++healthy >= 3) {
		overdue = false;
	}
}
}
