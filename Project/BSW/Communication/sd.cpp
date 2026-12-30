#include "BSW/Communication/sd.hpp"
#include "BSW/Communication/someip.hpp"

namespace cp::bsw {
bool Discovery::offer(View query, Writer &out, std::uint32_t address, std::uint16_t port)
{
	if (query.size() != 44 || read_be(query.first(8)) != 0xffff810000000024ULL ||
	    read_be(query.subspan(8, 2)) || !read_be(query.subspan(10, 2)) ||
	    read_be(query.subspan(12, 4)) != 0x01010200 || (query[16] & 0x7fU) != 0x40 ||
	    read_be(query.subspan(17, 7)) != 16 || read_be(query.subspan(24, 4)) ||
	    read_be(query.subspan(28, 2)) != SomeIp::service_id || read_be(query.last(4))) {
		return false;
	}
	const auto instance = read_be(query.subspan(30, 2));
	const auto minor = read_be(query.subspan(36, 4));
	if ((instance != 1 && instance != 0xffff) || (query[32] != 1 && query[32] != 0xff) ||
	    (minor != 0 && minor != 0xffffffffU)) {
		return false;
	}
	if (++session == 0) {
		reboot = false;
		session = 1;
	}
	append_be(out, 0xffff8100, 4);
	append_be(out, 48, 4);
	append_be(out, session, 4);
	append_be(out, 0x01010200, 4);
	append_be(out, reboot ? 0xc0000000U : 0x40000000U, 4);
	append_be(out, 16, 4);
	append_be(out, 0x01000010, 4); // OfferService，引用第一个 IPv4 Endpoint Option。
	append_be(out, SomeIp::service_id, 2);
	append_be(out, 1, 2);
	append_be(out, 0x01000003, 4); // 主版本 1，TTL 3 秒。
	append_be(out, 0, 4);
	append_be(out, 12, 4);
	append_be(out, 0x00090400, 4);
	append_be(out, address, 4);
	append_be(out, 6, 2);
	append_be(out, port, 2);
	return true;
}
}
