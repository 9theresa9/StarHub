#include "BSW/Communication/someip.hpp"

namespace cp::bsw {
static constexpr unsigned header_size = 16, freshness_size = 8;

/** @brief 构造应答头并回显当前请求标识。
 * @param[out] out 有界发送缓冲
 * @param[in] frame 已校验的请求
 * @param[in] length 应答载荷字节数
 */
static void response(Writer &out, View frame, std::size_t length)
{
	append_be(out, read_be(frame.first(4)), 4);
	append_be(out, 8 + length, 4);
	append_be(out, read_be(frame.subspan(8, 4)), 4);
	append_be(out, 0x01018000, 4);
}

/** @brief 校验台架请求并返回挑战或认证快照。
 * @param[out] out 当前连接的有界响应缓冲区
 * @param[in] frame 已完成 TCP 拆包的单条报文
 * @param[in] key 当前活动密钥
 * @param[in] data 单个调度时刻的车辆快照
 * @param[in,out] stats 协议计数，认证失败不回包
 */
void SomeIp::request(Writer &out, View frame, const Key &key, const Snapshot &data, EthernetStats &stats)
{
	if (frame.size() < header_size || read_be(frame.first(2)) != service_id ||
	    read_be(frame.subspan(4, 4)) != frame.size() - 8 ||
	    read_be(frame.subspan(12, 4)) != 0x01010000) {
		++stats.invalid;
		return;
	}
	const auto method = read_be(frame.subspan(2, 2));
	if (method == 1 && frame.size() == header_size) {
		const auto nonce = protection.nonce();
		response(out, frame, nonce.size());
		out.append(nonce);
		return;
	}
	constexpr unsigned request_size = 4; // P05 头和一个快照选择字节。
	if (method != 2 || frame.size() != header_size + request_size + freshness_size + SecOC::tag_size) {
		++stats.invalid;
		return;
	}
	if (!protection.verify(key, request_id, frame)) {
		++stats.auth;
		return;
	}
	const auto next = read_be(frame.subspan(header_size + request_size, freshness_size));
	if (next <= freshness) {
		++stats.replay;
		return;
	}
	const auto block = frame.subspan(header_size, request_size);
	if (block.back() != 1) {
		++stats.invalid;
		return;
	}
	switch (receiver.check(block, request_id)) {
		case Profile5::Result::crc:
		{
			++stats.crc;
			return;
		}

		case Profile5::Result::repeat:
		{
			++stats.repeat;
			return;
		}

		case Profile5::Result::sequence:
		{
			++stats.sequence;
			return;
		}

		case Profile5::Result::gap:
		{
			++stats.gaps;
			break;
		}

		case Profile5::Result::ok:
		{
			break;
		}
	}
	freshness = next;
	constexpr unsigned block_size = 13;
	response(out, frame, block_size + freshness_size + SecOC::tag_size);
	out.claim(3);
	append_be(out, data.speed, 2);
	out.push_back(data.soc);
	out.push_back(data.charge);
	append_be(out, data.supply, 2);
	append_be(out, data.faults, 4);
	Profile5::protect(out.data().subspan(header_size), response_id, tx++);
	append_be(out, freshness, freshness_size);
	protection.sign(key, response_id, out);
	++stats.served;
}
}
