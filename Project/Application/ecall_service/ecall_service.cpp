#include "Application/ecall_service/ecall_service.hpp"

namespace cp::asw {
void Emergency::trigger(Outputs &out)
{
	pending = true;
	++count;
	out.publish(Event::sos);
}
}
