#pragma once
#include "RTE/ports.hpp"

namespace cp::asw {
struct BusCounters {
	std::uint64_t sent = 0, errors = 0, inhibited = 0;
	bool tx_fault = false; ///< 仅本出口的后续成功发送可以恢复
};

/** @brief 每个输入只计一次，扇出时按出口另计副本。 */
struct Gateway {
	std::uint64_t rx = 0, rejected = 0, unmatched = 0, bad_length = 0;
	std::uint64_t tx = 0, failed = 0, blocked = 0, collected = 0;
	std::uint64_t observed = 0, decode_errors = 0;
	std::array<BusCounters, bus_limit> ports{};
	void observe(const RouteResult &result);
	bool delivery(std::size_t index, bool sent);
	bool tx_fault() const;
	bool consistent() const;
};
}
