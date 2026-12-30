#pragma once
#include "BSW/Communication/wire.hpp"

namespace cp::bsw {
/** @brief P05 固定偏移 0。接收端只在校验和序号窗口均通过后推进计数器。 */
class Profile5 {
	std::uint8_t last = 0xff;
public:
	enum class Result { ok, gap, crc, repeat, sequence };
	Result check(View block, std::uint16_t id);
	static Bytes protect(View payload, std::uint16_t id, std::uint8_t counter);
};
}
