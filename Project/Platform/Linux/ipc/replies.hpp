#pragma once
#include <cstdint>
#include <deque>
#include <string>
#include <vector>

namespace cp::host {
/** @brief 按提交代号隔离待确认响应，断开控制端时销毁该连接的所有响应。 */
class Replies {
	struct Packet {
		std::uint64_t ticket;
		std::string text;
	};
	std::deque<Packet> packets;
	std::size_t peak = 0;
	std::uint64_t failures = 0;
	bool paused = false;
public:
	void reset();
	bool cycle(int ep, int fd, std::vector<std::string> messages, bool reply,
		   std::uint64_t ticket, std::uint64_t durable);
	std::string status() const;
};
}
