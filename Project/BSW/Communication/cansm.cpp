#include "BSW/Communication/cansm.hpp"

namespace cp::bsw {
std::string_view CanSM::label() const
{
	switch (state) {
		case State::online:
			return "ONLINE";
		case State::off:
			return "BUS_OFF";
		case State::settling:
			return "SETTLING";
	}
	return "UNKNOWN";
}

void CanSM::signal(BusEvent event, Millis now)
{
	if (event == BusEvent::off && state != State::off) {
		state = State::off;
		++failures;
	} else if (event == BusEvent::restarted && state == State::off) {
		state = State::settling;
		resume_at = now + 100;
	}
}

bool CanSM::advance(Millis now)
{
	if (state != State::settling || now < resume_at) {
		return false;
	}
	state = State::online;
	return true;
}
}
