#include "Platform/Linux/bench/replay.hpp"
#include "Platform/Linux/bench/commands.hpp"
#include "Platform/Linux/storage/checkpoint.hpp"
#include <iostream>
#include <limits>
#include <stdexcept>

namespace cp::host {
int replay(Runtime &rt, Storage &storage)
{
	rt.set_transmitter([&](const bsw::Frame &frame) {
		rt.output.push_back(render(frame));
		return true;
	});
	int status = 0;
	char line[128];
	while (std::cin.getline(line, sizeof(line)) || std::cin.gcount()) {
		const auto bytes = std::cin.gcount();
		const bool too_long = std::cin.fail();
		if (too_long) {
			if (std::cin.bad()) {
				return 1;
			}
			std::cin.clear();
			std::cin.ignore(std::numeric_limits<std::streamsize>::max(), '\n');
		}
		// gcount 包括已读的换行符，文件末尾最后一行可能没有换行。
		const auto size = static_cast<std::size_t>(bytes - (std::cin.eof() ? 0 : 1));
		if (too_long || !command(rt, {line, size}, false)) {
			std::cerr << "Rejected input\n";
			status = 2;
		} else {
			rt.dispatch();
		}
		storage.commit();
		if (!rt.output.empty()) {
			for (const auto &msg : rt.output) {
				std::cout << msg << '\n';
			}
			rt.output.clear();
			if (!std::cout.flush()) {
				throw std::runtime_error("output unavailable");
			}
		}
	}
	return std::cin.bad() ? 1 : status;
}
}
