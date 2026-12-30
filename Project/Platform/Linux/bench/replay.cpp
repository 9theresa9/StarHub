#include "Platform/Linux/bench/replay.hpp"
#include "Platform/Linux/bench/commands.hpp"
#include "Platform/Linux/storage/checkpoint.hpp"
#include <iostream>
#include <stdexcept>

namespace cp::host {
int replay(Runtime &rt, Storage &storage)
{
	rt.set_transmitter([&](const bsw::Frame &frame) {
		rt.output.push_back(render(frame));
		return true;
	});
	int status = 0;
	std::string line;
	bool too_long = false;
	auto submit = [&] {
		if (too_long || !command(rt, line, false)) {
			std::cerr << "Rejected input\n";
			status = 2;
		} else {
			rt.dispatch();
		}
		storage.commit();
		for (const auto &msg : rt.output) {
			std::cout << msg << '\n';
		}
		rt.output.clear();
		std::cout.flush();
		if (!std::cout) {
			throw std::runtime_error("output unavailable");
		}
		line.clear();
		too_long = false;
	};
	char c;
	while (std::cin.get(c)) {
		if (c == '\n') {
			submit();
		} else if (line.size() < 127) {
			line += c;
		} else {
			too_long = true;
		}
	}
	if (!line.empty() || too_long) {
		submit();
	}
	return std::cin.bad() ? 1 : status;
}
}
