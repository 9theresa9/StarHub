#include "BSW/Communication/e2e.hpp"

namespace cp::bsw {
/** @brief 按固定顺序累积载荷及数据标识符。
 * @param[in] body 受保护载荷
 * @param[in] id 数据标识符
 * @return 台架 P05 校验和
 */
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

/** @brief 在载荷首部写入计数和校验值。
 * @param[in,out] block 预留了三字节头的载荷
 * @param[in] id 数据标识符
 * @param[in] counter 发送序号
 */
void Profile5::protect(Buffer block, std::uint16_t id, std::uint8_t counter)
{
	if (block.size() < 3) {
		throw std::length_error("missing P05 header");
	}
	block[2] = counter;
	const auto crc = checksum(View(block).subspan(2), id);
	block[0] = static_cast<std::uint8_t>(crc);
	block[1] = static_cast<std::uint8_t>(crc >> 8U);
}

/** @brief 校验后才推进接收计数器。
 * @param[in] block 含保护头的载荷
 * @param[in] id 数据标识符
 * @return 区分校验异常、重复、跳号和正常接收
 */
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
