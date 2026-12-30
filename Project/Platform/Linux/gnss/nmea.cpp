#include "Platform/Linux/gnss/nmea.hpp"
#include <charconv>
#include <cmath>

namespace cp::host {
static std::optional<int> angle(std::string_view value, std::string_view direction, bool lat)
{
	auto split = lat ? 2U : 3U;
	if (value.size() < split + 2 || (value.size() > split + 2 && value[split + 2] != '.') ||
	    value.find_first_not_of("0123456789.") != value.npos ||
	    (direction != (lat ? "N" : "E") && direction != (lat ? "S" : "W"))) {
		return {};
	}
	int deg = 0;
	double minute = 0;
	auto mid = value.data() + split;
	auto end = value.data() + value.size();
	auto a = std::from_chars(value.data(), mid, deg);
	auto b = std::from_chars(mid, end, minute, std::chars_format::fixed);
	if (a.ec != std::errc{} || a.ptr != mid || b.ec != std::errc{} || b.ptr != end ||
	    minute >= 60 || deg + minute / 60 > (lat ? 90 : 180)) {
		return {};
	}
	auto units = static_cast<int>(std::lround((deg + minute / 60) * 1e7));
	return direction == "S" || direction == "W" ? -units : units;
}

std::optional<Position> parse_rmc(std::string_view s)
{
	if (s.size() < 12 || s.front() != '$' || s.find('*') != s.size() - 3) {
		return {};
	}
	unsigned sum = 0;
	auto end = s.data() + s.size();
	auto result = std::from_chars(end - 2, end, sum, 16);
	if (result.ec != std::errc{} || result.ptr != end) {
		return {};
	}
	s = s.substr(1, s.size() - 4);
	for (char ch : s) {
		sum ^= static_cast<unsigned char>(ch);
	}
	std::array<std::string_view,7> fields;
	for (auto &part : fields) {
		auto comma = s.find(',');
		if (comma == s.npos) {
			return {};
		}
		part = s.substr(0, comma);
		s.remove_prefix(comma + 1);
	}
	if (sum || (fields[0] != "GNRMC" && fields[0] != "GPRMC") || fields[2] != "A") {
		return {};
	}
	auto lat = angle(fields[3], fields[4], true);
	auto lon = angle(fields[5], fields[6], false);
	if (lat && lon) {
		return Position{*lat, *lon};
	}
	return {};
}
}
