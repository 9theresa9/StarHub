#include "BSW/Diagnostics/doip.hpp"

namespace cp::bsw {
static constexpr std::uint16_t tester = 0x0e00, entity = 0x1000;

static Bytes packet(std::uint16_t type, std::size_t size)
{
	Bytes out{2, 0xfd};
	append_be(out, type, 2);
	append_be(out, size, 4);
	return out;
}

static Bytes nack(std::uint8_t code)
{
	auto out = packet(0, 1);
	out.push_back(code);
	return out;
}

static Bytes addressed(std::uint16_t type, std::size_t size, std::uint16_t destination)
{
	auto out = packet(type, size + 4);
	append_be(out, entity, 2);
	append_be(out, destination, 2);
	return out;
}

static std::string encode(View pdu)
{
	std::string hex;
	for (auto byte : pdu) {
		hex += "0123456789ABCDEF"[byte >> 4U];
		hex += "0123456789ABCDEF"[byte & 15U];
	}
	return hex;
}

static unsigned nibble(char digit)
{
	return static_cast<unsigned>(digit <= '9' ? digit - '0' : digit - 'A' + 10);
}

Bytes DoIP::request(View frame, const Dem &dem, Millis now)
{
	if (frame.size() < 8 || frame[0] != 2 || frame[1] != 0xfd) {
		return nack(0);
	}
	const auto type = read_be(frame.subspan(2, 2));
	const auto body = frame.subspan(8);
	if (read_be(frame.subspan(4, 4)) != body.size()) {
		return nack(4);
	}
	if (type == 5) {
		if (body.size() != 7) {
			return nack(4);
		}
		const auto source = read_be(body.first(2));
		activated = source == tester && body[2] == 0 && read_be(body.last(4)) == 0;
		dcm = {};
		auto out = packet(6, 9);
		append_be(out, source, 2);
		append_be(out, entity, 2);
		out.push_back(activated ? 0x10 : (source == tester ? 0x06 : 0x00));
		append_be(out, 0, 4);
		return out;
	}
	if (type != 0x8001) {
		return nack(1);
	}
	if (body.size() < 5 || body.size() > 68) {
		return nack(4);
	}
	const auto source = static_cast<std::uint16_t>(read_be(body.first(2)));
	const bool allowed = activated && source == tester;
	if (!allowed || read_be(body.subspan(2, 2)) != entity) {
		auto out = addressed(0x8003, 1, source);
		out.push_back(allowed ? 3 : 2);
		return out;
	}
	auto ack = addressed(0x8002, 1, tester);
	ack.push_back(0);
	const auto pdu = encode(body.subspan(4));
	// 即使 Dcm 将来开放写入，台架以太网仍仅允许会话管理和读取。
	const auto reply = (body[4] == 0x10 || body[4] == 0x19 || body[4] == 0x22 || body[4] == 0x3e) ?
		dcm.diagnostic(pdu, dem, now) : "7F" + pdu.substr(0, 2) + "11";
	if (!reply.empty()) {
		const auto header = addressed(0x8001, reply.size() / 2, tester);
		ack.insert(ack.end(), header.begin(), header.end());
		for (std::size_t i = 0; i < reply.size(); i += 2) {
			ack.push_back(static_cast<std::uint8_t>(nibble(reply[i]) * 16 + nibble(reply[i + 1])));
		}
	}
	return ack;
}
}
