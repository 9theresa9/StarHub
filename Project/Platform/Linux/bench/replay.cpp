#include "Platform/Linux/bench/replay.hpp"
#include "Platform/Linux/bench/commands.hpp"
#include "Platform/Linux/storage/checkpoint.hpp"
#include <cerrno>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <unistd.h>

namespace cp::host {
/** @brief 仅跨块的行尾需要搬移。保持逐条提交，下一次阻塞读取前刷新整批响应。 */
int replay(Runtime &rt, Storage &storage)
{
	rt.set_transmitter([&](const bsw::Frame &frame) {
		if (rt.record_bench) {
			rt.record_bench(frame, rt.time_ms(), true);
		}
		rt.output.push_back(render(frame));
		return true;
	});
	int status = 0;
	bool discard = false;
	auto submit = [&](std::string_view line) {
		if (discard || !command(rt, line, false)) {
			std::cerr << "Rejected input\n";
			status = 2;
		} else {
			rt.dispatch();
		}
		discard = false;
		storage.commit();
		for (const auto &msg : rt.output) {
			std::cout << msg << '\n';
		}
		rt.output.clear();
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
		discard = discard || rest.size() > 127;
		used = discard ? 0 : rest.size();
		if (used && rest.data() != block) {
			std::memmove(block, rest.data(), used);
		}
	}
}
}
