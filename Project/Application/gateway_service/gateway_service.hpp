#pragma once
#include "RTE/ports.hpp"

namespace cp::asw {
/** @brief 记录转发结果与采集结果。只有实际尝试发送的帧能够更新 TX 故障。 */
struct Gateway {
	std::uint64_t rx = 0, rejected = 0, unmatched = 0, bad_length = 0;
	std::uint64_t tx = 0, failed = 0, blocked = 0, collected = 0;
	void observe(const RouteResult &result, Outputs &out);
	bool consistent() const;
};
}
