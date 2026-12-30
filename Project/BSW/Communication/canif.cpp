#include "BSW/Communication/canif.hpp"

namespace cp::bsw {
bool CanIf::accepts(const Frame &f)
{
	return f.bus == 'A' && f.id < 2048 && !f.unsupported && f.length <= f.data.size();
}
}
