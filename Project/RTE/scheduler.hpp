#pragma once
#include "RTE/ports.hpp"

namespace cp {
/** @brief 回放与实时时钟共用的单调时间和周期释放规则。 */
class Scheduler {
	Millis current = 0, next_report = 0;
	std::uint64_t releases = 0, same_time = 0, routing_only = 0;
	bool pending = false;
public:
	Millis time() const { return current; }
	bool advance(Millis time_ms);
	void request_product() { pending = true; }
	bool product_pending() const { return pending; }
	bool release(RunScope scope);
	std::uint64_t runs() const { return releases; }
	std::uint64_t skipped() const { return same_time; }
	std::uint64_t fast_runs() const { return routing_only; }
	void arm(Millis interval_ms);
	bool due(Mode mode, Millis interval_ms);
};
}
