#include "Application/ota_service/ota_service.hpp"

namespace cp::asw {
static bool parked_ok(Conditions c)
{
	return c.mode == Mode::parked && !c.sos && c.power_ok;
}

bool Upgrade::request(UpdateRequest action, Millis now, Conditions c)
{
	if (action == UpdateRequest::begin && state == Update::idle && parked_ok(c) && c.connected) {
		state = Update::downloading;
		deadline = now + 60000;
	} else if (action == UpdateRequest::ready && state == Update::downloading && parked_ok(c) && c.connected) {
		state = Update::trial;
		deadline = now + 30000;
	} else if (action == UpdateRequest::confirm && state == Update::trial && parked_ok(c)) {
		++commits;
		state = Update::idle;
	} else if (action == UpdateRequest::cancel && state != Update::idle) {
		++aborts;
		state = Update::idle;
	} else {
		return false;
	}
	return true;
}

bool Upgrade::run(Millis now, Conditions c)
{
	if (state != Update::idle && (now >= deadline || !parked_ok(c) ||
	    (state == Update::downloading && !c.connected))) {
		return request(UpdateRequest::cancel, now, c);
	}
	return false;
}
}
