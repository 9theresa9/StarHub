#pragma once
#include "RTE/ports.hpp"

namespace cp::asw {
struct Tx {
	bool login = false, heartbeat = false, upload = false;
	unsigned retry = 0;
};
struct Telematics {
	Session session = Session::offline;
	std::uint64_t uploads = 0, timeouts = 0, acked = 0;
	std::optional<std::uint64_t> outstanding;
	/** @brief 当前在途队头已重发的次数，无在途记录时返回零。 */
	unsigned retries() const { return outstanding ? attempts : 0U; }
	void link(bool up, Millis now);
	bool authenticated(Millis now);
	bool acknowledge(std::uint64_t seq, Outputs &out);
	Tx run(Millis now, std::optional<std::uint64_t> head, Outputs &out);
private:
	unsigned attempts = 0;
	Millis login_at = 0, heartbeat_at = 0, retry_at = 0;
};
}
