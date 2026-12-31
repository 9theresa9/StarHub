#include "RTE/scheduler.hpp"
#include <cassert>
#include <stdexcept>

/** @brief 校验时间边界、暂停及跨周期行为。
 * @return 断言通过时返回零
 */
int main()
{
	cp::Scheduler schedule;
	assert(schedule.advance(0));
	assert(schedule.release(cp::RunScope::product));
	assert(!schedule.advance(0) && schedule.skipped() == 1);
	assert(!schedule.release(cp::RunScope::routing) && schedule.fast_runs() == 1);
	schedule.request_product();
	assert(schedule.product_pending() && schedule.release(cp::RunScope::routing));
	assert(!schedule.product_pending() && schedule.runs() == 3);
	assert(cp::quality(false, 10, true, 1) == cp::SignalQuality::offline);
	assert(cp::quality(true, 0, false, 1) == cp::SignalQuality::missing);
	assert(cp::quality(true, 10, true, 10) == cp::SignalQuality::stale);
	assert(cp::quality(true, 10, false, 1) == cp::SignalQuality::invalid);
	assert(cp::quality(true, 10, true, 1) == cp::SignalQuality::valid);
	schedule.arm(100);
	schedule.advance(100);
	assert(!schedule.due(cp::Mode::sleep, 100));
	assert(schedule.due(cp::Mode::driving, 100));
	assert(!schedule.due(cp::Mode::driving, 100));
	schedule.advance(999);
	assert(schedule.due(cp::Mode::driving, 100));
	assert(!schedule.due(cp::Mode::driving, 100));
	for (cp::Millis invalid : {cp::Millis{998}, cp::max_time_ms + 1, cp::Millis{UINT64_MAX}}) {
		try {
			schedule.advance(invalid);
			assert(false);
		} catch (const std::runtime_error &) {
			assert(schedule.time() == 999);
		}
	}
	return 0;
}
