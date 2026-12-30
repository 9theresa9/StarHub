#include "BSW/Diagnostics/doip.hpp"

namespace cp::bsw {
static constexpr std::uint16_t tester = 0x0e00, entity = 0x1000;

static void packet(Writer &out, std::uint16_t type, std::size_t size)
{
	append_be(out, 0x02fd, 2);
	append_be(out, type, 2);
	append_be(out, size, 4);
}

static void nack(Writer &out, std::uint8_t code)
{
	packet(out, 0, 1);
	out.push_back(code);
}

static void addressed(Writer &out, std::uint16_t type, std::size_t size, std::uint16_t destination)
{
	packet(out, type, size + 4);
	append_be(out, entity, 2);
	append_be(out, destination, 2);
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

void DoIP::request(Writer &out, View frame, const Dem &dem, Millis now)
{
	if (frame.size() < 8 || frame[0] != 2 || frame[1] != 0xfd) {
		return nack(out, 0);
	}
	const auto type = read_be(frame.subspan(2, 2));
	const auto body = frame.subspan(8);
	if (read_be(frame.subspan(4, 4)) != body.size()) {
		return nack(out, 4);
	}
	if (type == 5) {
		if (body.size() != 7) {
			return nack(out, 4);
		}
		const auto source = read_be(body.first(2));
		activated = source == tester && body[2] == 0 && read_be(body.last(4)) == 0;
		dcm = {};
		packet(out, 6, 9);
		append_be(out, source, 2);
		append_be(out, entity, 2);
		out.push_back(activated ? 0x10 : (source == tester ? 0x06 : 0x00));
		append_be(out, 0, 4);
		return;
	}
	if (type != 0x8001) {
		return nack(out, 1);
	}
	if (body.size() < 5 || body.size() > 68) {
		return nack(out, 4);
	}
	const auto source = static_cast<std::uint16_t>(read_be(body.first(2)));
	const bool allowed = activated && source == tester;
	if (!allowed || read_be(body.subspan(2, 2)) != entity) {
		addressed(out, 0x8003, 1, source);
		out.push_back(allowed ? 3 : 2);
		return;
	}
	addressed(out, 0x8002, 1, tester);
	out.push_back(0);
	const auto pdu = encode(body.subspan(4));
	// 即使 Dcm 将来开放写入，台架以太网仍仅允许会话管理和读取。
	const auto reply = (body[4] == 0x10 || body[4] == 0x19 || body[4] == 0x22 || body[4] == 0x3e) ?
		dcm.diagnostic(pdu, dem, now) : "7F" + pdu.substr(0, 2) + "11";
	if (!reply.empty()) {
		addressed(out, 0x8001, reply.size() / 2, tester);
		for (std::size_t i = 0; i < reply.size(); i += 2) {
			out.push_back(static_cast<std::uint8_t>(nibble(reply[i]) * 16 + nibble(reply[i + 1])));
		}
	}
}
}
