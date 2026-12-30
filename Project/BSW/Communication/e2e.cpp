#include "BSW/Communication/e2e.hpp"

namespace cp::bsw {
static std::uint16_t checksum(View body, std::uint16_t id)
{
	unsigned crc = 0xffff;
	auto update = [&](unsigned octet) {
		crc ^= octet << 8U;
		for (unsigned bit = 0; bit < 8; ++bit) {
			crc = ((crc << 1U) ^ ((crc & 0x8000U) ? 0x1021U : 0U)) & 0xffffU;
		}
	};
	for (auto octet : body) {
		update(octet);
	}
	update(id & 255U);
	update(id >> 8U);
	return static_cast<std::uint16_t>(crc);
}

Bytes Profile5::protect(View payload, std::uint16_t id, std::uint8_t counter)
{
	Bytes block{0, 0, counter};
	for (auto byte : payload) {
		block.push_back(byte);
	}
	const auto crc = checksum(View(block).subspan(2), id);
	block[0] = static_cast<std::uint8_t>(crc);
	block[1] = static_cast<std::uint8_t>(crc >> 8U);
	return block;
}

Profile5::Result Profile5::check(View block, std::uint16_t id)
{
	if (block.size() < 3 || checksum(block.subspan(2), id) != (block[0] | (block[1] << 8))) {
		return Result::crc;
	}
	const auto delta = static_cast<std::uint8_t>(block[2] - last);
	if (delta == 0) {
		return Result::repeat;
	}
	if (delta > 4) {
		return Result::sequence;
	}
	last = block[2];
	return delta == 1 ? Result::ok : Result::gap;
}
}
