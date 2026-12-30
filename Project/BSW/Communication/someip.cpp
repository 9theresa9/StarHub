#include "BSW/Communication/someip.hpp"

namespace cp::bsw {
static constexpr std::uint16_t service_id = 0x5100;
static constexpr std::uint16_t request_id = 0x5101, response_id = 0x5102;
static constexpr unsigned header_size = 16, freshness_size = 8;

static Bytes response(View frame, std::size_t length)
{
	Bytes out;
	out.reserve(header_size + length);
	append_be(out, read_be(frame.first(4)), 4);
	append_be(out, 8 + length, 4);
	append_be(out, read_be(frame.subspan(8, 4)), 4);
	append_be(out, 0x01018000, 4);
	return out;
}

Bytes SomeIp::request(View frame, const Key &key, const Snapshot &data, EthernetStats &stats)
{
	if (frame.size() < header_size || read_be(frame.first(2)) != service_id ||
	    read_be(frame.subspan(4, 4)) != frame.size() - 8 ||
	    read_be(frame.subspan(12, 4)) != 0x01010000) {
		++stats.invalid;
		return {};
	}
	const auto method = read_be(frame.subspan(2, 2));
	if (method == 1 && frame.size() == header_size) {
		const auto nonce = protection.nonce();
		auto out = response(frame, nonce.size());
		out.insert(out.end(), nonce.begin(), nonce.end());
		return out;
	}
	constexpr unsigned request_size = 4; // P05 头和一个快照选择字节。
	if (method != 2 || frame.size() != header_size + request_size + freshness_size + SecOC::tag_size) {
		++stats.invalid;
		return {};
	}
	if (!protection.verify(key, request_id, frame)) {
		++stats.auth;
		return {};
	}
	const auto next = read_be(frame.subspan(header_size + request_size, freshness_size));
	if (next <= freshness) {
		++stats.replay;
		return {};
	}
	const auto block = frame.subspan(header_size, request_size);
	if (block.back() != 1) {
		++stats.invalid;
		return {};
	}
	switch (receiver.check(block, request_id)) {
	case Profile5::Result::crc: ++stats.crc; return {};
	case Profile5::Result::repeat: ++stats.repeat; return {};
	case Profile5::Result::sequence: ++stats.sequence; return {};
	case Profile5::Result::gap: ++stats.gaps; break;
	case Profile5::Result::ok: break;
	}
	freshness = next;
	Bytes payload;
	append_be(payload, data.speed, 2);
	payload.push_back(data.soc);
	payload.push_back(data.charge);
	append_be(payload, data.supply, 2);
	append_be(payload, data.faults, 4);
	const auto protected_data = Profile5::protect(payload, response_id, tx++);
	auto out = response(frame, protected_data.size() + freshness_size + SecOC::tag_size);
	out.insert(out.end(), protected_data.begin(), protected_data.end());
	append_be(out, freshness, freshness_size);
	protection.sign(key, response_id, out);
	++stats.served;
	return out;
}
}
