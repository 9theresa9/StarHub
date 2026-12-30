#include "Application/gateway_service/gateway_service.hpp"

namespace cp::asw {
void Gateway::observe(const RouteResult &result, Outputs &out)
{
	++rx;
	switch (result.state) {
		case RouteState::rejected:
			++rejected;
			break;

		case RouteState::unmatched:
			++unmatched;
			break;

		case RouteState::bad_length:
			++bad_length;
			break;

		case RouteState::blocked:
			++blocked;
			break;

		case RouteState::forwarded:
			++tx;
			out.report(Fault::tx, false);
			break;

		case RouteState::failed:
			++failed;
			out.report(Fault::tx, true);
			break;
	}
	if (result.collected) {
		++collected;
	}
}

bool Gateway::consistent() const
{
	return rx == rejected + unmatched + bad_length + blocked + tx + failed &&
	       collected <= blocked + tx + failed;
}
}
