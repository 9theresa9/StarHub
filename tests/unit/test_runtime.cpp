#include "RTE/runtime.hpp"
#include <cassert>
#include <stdexcept>

/** @brief 验证同刻输入仍处理、查询不执行写操作且时间不可回退。
 * @return 全部断言通过返回零
 */
int main()
{
	using namespace cp;
	bsw::NvM memory;
	Runtime runtime(memory, [] { return false; });
	runtime.advance(0);
	runtime.advance(0);
	assert(runtime.runs() == 1 && runtime.skipped() == 1);
	runtime.ignition(true);
	runtime.dispatch();
	runtime.advance(1);
	assert(runtime.runs() == 3 && runtime.time_ms() == 1);
	try {
		runtime.advance(0);
		assert(false);
	} catch (const std::runtime_error &) {
		assert(runtime.time_ms() == 1);
	}
	unsigned marks = 0;
	runtime.connect_recorder({}, [&](Trigger reason, Millis now) {
		++marks;
		return reason == Trigger::manual && now == 1;
	}, {});
	const auto &view = runtime;
	const auto before = view.status();
	assert(!runtime.query("CLEAR") && !runtime.query("MARK"));
	assert(!marks && runtime.drain().empty());
	assert(runtime.query("STATUS") && runtime.drain() == std::vector<std::string>{before});
	runtime.emit("previous");
	auto batch = runtime.drain();
	const auto capacity = batch.capacity();
	runtime.emit("current");
	batch = runtime.drain(std::move(batch));
	assert(batch == std::vector<std::string>{"current"});
	auto recycled = runtime.drain();
	assert(recycled.empty() && recycled.capacity() == capacity);
	assert(runtime.mark_recording() && marks == 1);
	runtime.clear_history();
	runtime.load_routes("BUS A a\nBUS B b\nCOLLECT A\nROUTE A 125 0 DRIVE B\n");
	runtime.dispatch(runtime.can(bsw::Frame{.id = 0x125}));
	assert(runtime.fast_runs() == 1);
	const bsw::Frame sample{.id = 0x123, .length = 2};
	runtime.dispatch(runtime.can(sample));
	assert(runtime.fast_runs() == 1 && runtime.snapshot().speed == 0);
	runtime.port_state('A', PortState::paused);
	runtime.dispatch(RunScope::routing);
	assert(runtime.fast_runs() == 1 && runtime.snapshot().speed == UINT16_MAX);
	assert(!runtime.permits_diagnostics('A'));
	runtime.port_state('A', PortState::available);
	assert(runtime.snapshot().speed == UINT16_MAX);
	runtime.dispatch(runtime.can(sample));
	assert(runtime.snapshot().speed == 0);
	return 0;
}
