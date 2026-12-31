#include "Platform/Linux/bench/replay.hpp"
#include "Platform/Linux/bench/commands.hpp"
#include <cerrno>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <unistd.h>

namespace cp::host {
/** @brief 逐行回放和提交，在下一次阻塞读取前刷新整批响应。
 * @param[in,out] rt 持有虚拟时钟的产品运行时
 * @param[in,out] storage 逐条同步提交的存储后端
 * @return 正常为零，读写失败为一，存在拒绝输入为二
 */
int replay(Runtime &rt, bsw::CheckpointPort &storage)
{
	rt.set_transmitter([&](const bsw::Frame &frame) {
		rt.record(frame, true);
		rt.emit(render(frame));
		return true;
	});
	int status = 0;
	bool discard = false;
	auto submit = [&](std::string_view line) {
		const auto before = rt.runs();
		if (discard || !command(rt, line, false)) {
			std::cerr << "Rejected input\n";
			status = 2;
		} else if (rt.runs() == before) {
			// TICK 已在推进时间时执行到期任务，其余输入仍逐条调度。
			rt.dispatch();
		}
		discard = false;
		if (storage.dirty()) {
			storage.persist(storage.capture());
		}
		for (const auto &msg : rt.drain()) {
			std::cout << msg << '\n';
		}
	};
	char block[8192];
	std::size_t used = 0;
	for (;;) {
		const auto n = read(STDIN_FILENO, block + used, sizeof(block) - used);
		if (n < 0) {
			if (errno == EINTR) {
				continue;
			}
			return 1;
		}
		std::string_view rest(block, used + static_cast<std::size_t>(n));
		for (auto end = rest.find('\n'); end != rest.npos; end = rest.find('\n')) {
			submit(rest.substr(0, end));
			rest.remove_prefix(end + 1);
		}
		if (!n && (discard || !rest.empty())) {
			submit(rest);
		}
		if (!std::cout.flush()) {
			throw std::runtime_error("output unavailable");
		}
		if (!n) {
			return status;
		}
		discard = discard || rest.size() > 159;
		used = discard ? 0 : rest.size();
		if (used && rest.data() != block) {
			std::memmove(block, rest.data(), used);
		}
	}
}
}
