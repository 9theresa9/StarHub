#include "Application/platform_service/platform_service.hpp"

namespace cp::asw {
void Telematics::link(bool up, Millis now)
{
	if (up == (session != Session::offline)) {
		return;
	}
	session = up ? Session::login : Session::offline;
	login_at = now;
	outstanding.reset();
	attempts = 0;
}

bool Telematics::authenticated(Millis now)
{
	if (session != Session::login) {
		return false;
	}
	session = Session::online;
	heartbeat_at = now + 15000;
	return true;
}

bool Telematics::acknowledge(std::uint64_t seq, Outputs &out)
{
	if (!outstanding || *outstanding != seq || session != Session::online) {
		return false;
	}
	outstanding.reset();
	attempts = 0;
	++acked;
	out.report(Fault::ack, false);
	out.report(Fault::full, false);
	return true;
}

/** @brief 仅在队头收到确认后推进。三次重试耗尽后重建会话。 */
Tx Telematics::run(Millis now, std::optional<std::uint64_t> head, Outputs &out)
{
	Tx tx;
	if (session == Session::login && now >= login_at) {
		tx.login = true;
		login_at = now + 5000;
	}
	if (session != Session::online) {
		return tx;
	}
	if (now >= heartbeat_at) {
		heartbeat_at = now + 15000;
		tx.heartbeat = true;
	}
	if (!head || (outstanding && now < retry_at)) {
		return tx;
	}
	if (outstanding) {
		++timeouts;
		out.report(Fault::ack, true);
		if (attempts == 3) {
			outstanding.reset();
			attempts = 0;
			session = Session::login;
			login_at = now + 5000;
			return tx;
		}
		++attempts;
	}
	outstanding = head;
	retry_at = now + 3000;
	tx.retry = attempts;
	tx.upload = true;
	++uploads;
	return tx;
}
}
