#include "RTE/update.hpp"
#include <cassert>

/** @brief 检查同步验签、队满、取消、迟到回执及授权撤销。
 * @return 所有断言通过时返回零
 */
int main()
{
	using namespace cp;
	using Source = UpdateFlow::Source;
	using Result = UpdateFlow::Result;
	const Conditions parked{Mode::parked, false, true, true};
	UpdateFlow flow([] { return false; });
	assert(flow.request(UpdateRequest::begin, Source::local, 0, parked) == Result::applied);
	assert(flow.request(UpdateRequest::ready, Source::local, 1, parked) == Result::invalid_image);
	assert(flow.state().aborts == 1);
	flow.bind([] { return false; });
	assert(flow.request(UpdateRequest::begin, Source::remote, 2, parked) == Result::applied);
	assert(flow.request(UpdateRequest::ready, Source::remote, 3, parked) == Result::refused);
	assert(!flow.waiting());
	flow.bind([] { return true; });
	assert(flow.request(UpdateRequest::ready, Source::remote, 4, parked) == Result::pending);
	assert(flow.waiting() == Source::remote);
	assert(flow.request(UpdateRequest::cancel, Source::local, 5, parked) == Result::applied);
	assert(flow.request(UpdateRequest::begin, Source::local, 6, parked) == Result::refused);
	assert(flow.complete(true, true, 7, parked) == Result::refused);
	assert(flow.request(UpdateRequest::begin, Source::local, 8, parked) == Result::applied);
	assert(flow.request(UpdateRequest::ready, Source::remote, 9, parked) == Result::pending);
	assert(flow.complete(true, false, 10, parked) == Result::refused);
	assert(flow.state().state == Update::downloading);
	assert(flow.request(UpdateRequest::ready, Source::local, 11, parked) == Result::pending);
	assert(flow.complete(true, true, 12, parked) == Result::applied);
	assert(flow.complete(true, true, 13, parked) == Result::refused);
	assert(flow.state().state == Update::trial);
	auto moving = parked;
	moving.stationary = false;
	assert(flow.request(UpdateRequest::confirm, Source::local, 14, moving) == Result::refused);
	assert(flow.run(14, moving) && flow.state().state == Update::idle);
	assert(flow.request(UpdateRequest::begin, Source::local, 15, parked) == Result::applied);
	assert(flow.request(UpdateRequest::ready, Source::local, 16, parked) == Result::pending);
	auto unknown = parked;
	unknown.missing_required_speed = true;
	assert(flow.run(17, unknown));
	assert(flow.complete(true, true, 18, parked) == Result::refused);
	assert(flow.state().commits == 0);
	return 0;
}
