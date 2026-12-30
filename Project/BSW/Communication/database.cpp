#include "BSW/Communication/database.hpp"
#include "BSW/Communication/com.hpp"
#include <cmath>
#include <set>
#include <sstream>
#include <stdexcept>

namespace cp::bsw {
static void require(bool ok)
{
	if (!ok) {
		throw std::invalid_argument("invalid NCU signal matrix");
	}
}

Database::Database(std::string_view data)
{
	std::istringstream in{std::string(data)};
	std::string version;
	unsigned count = 0;
	in >> version >> count;
	require(version == "NCU1" && count && count <= 4096);
	std::set<std::string> names, bindings;
	std::map<unsigned, std::uint64_t> occupied;
	for (unsigned i = 0; i < count; ++i) {
		unsigned id, length, motorola, sign;
		Entry item{};
		auto &field = item.field;
		require(bool(in >> id >> length >> item.name >> field.start >> field.width >> motorola >> sign
			>> item.factor >> item.offset >> item.low >> item.high >> item.fallback >> item.timeout >> item.role));
		require(id < 2048 && length && length <= 8 && motorola <= 1 && sign <= 1 &&
			field.width && field.width <= 32 && item.timeout && item.timeout <= 60000 &&
			item.factor != 0 && item.low <= item.high && item.name.size() <= 96 &&
			item.name.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.") == item.name.npos &&
			names.insert(item.name).second);
		if (item.role != "raw") {
			require((item.role == "speed" || item.role == "soc" || item.role == "charge" ||
				item.role == "alarms") && bindings.insert(item.role).second);
		}
		field.order = motorola ? Order::motorola : Order::intel;
		field.signed_value = sign != 0;
		auto &message = messages[id];
		require(!message.length || message.length == length);
		message.length = length;
		auto &mask = occupied[id];
		auto pos = field.start;
		for (unsigned bit = 0; bit < field.width; ++bit) {
			require(pos < length * 8 && !(mask & (std::uint64_t{1} << pos)));
			mask |= std::uint64_t{1} << pos;
			pos = next_bit(pos, field.order);
		}
		message.fields.push_back(std::move(item));
	}
	in >> std::ws;
	require(in.eof());
	for (const auto &[id, message] : messages) {
		Millis alarm = 0, soc = 0;
		for (const auto &field : message.fields) {
			if (field.role == "alarms") {
				alarm = field.timeout;
			} else if (field.role == "soc") {
				soc = field.timeout;
			}
		}
		require(!alarm || alarm == soc);
	}
}

RouteResult Database::receive(const Frame &frame, bool awake, Millis now)
{
	const auto match = messages.find(frame.id);
	if (match == messages.end()) {
		return {RouteState::unmatched};
	}
	auto &message = match->second;
	if (frame.length != message.length) {
		return {RouteState::bad_length};
	}
	RouteResult result{RouteState::blocked};
	if (!awake) {
		return result;
	}
	result.collected = true;
	const auto data = std::span(frame.data).first(frame.length);
	int flags = 0;
	for (auto &entry : message.fields) {
		const auto raw = extract(entry.field, data);
		entry.value = std::fma(static_cast<double>(raw.value_or(0)), entry.factor, entry.offset);
		entry.valid = raw && entry.value >= entry.low && entry.value <= entry.high;
		entry.until = now + entry.timeout;
		if (entry.role == "raw") {
			continue;
		}
		const bool speed = entry.role == "speed";
		const double physical = speed ? entry.value * 100 : entry.value;
		const int maximum = speed ? 30000 : entry.role == "soc" ? 100 : entry.role == "charge" ? 3 : 7;
		entry.valid = entry.valid && physical >= 0 && physical <= maximum + 1e-7 &&
			(speed || std::abs(std::round(physical) - physical) < 1e-7);
		const auto value = entry.valid ? static_cast<int>(std::round(physical)) : -1;
		if (entry.role == "alarms") {
			flags = value;
		} else {
			const auto signal = speed ? Signal::speed : entry.role == "soc" ? Signal::battery : Signal::charging;
			result.samples[static_cast<unsigned>(signal)] = Sample{signal, value, 0, entry.timeout};
		}
	}
	if (auto &soc = result.samples[static_cast<unsigned>(Signal::battery)]) {
		soc->flags = flags;
	}
	return result;
}

std::string Database::query(std::string_view name, Millis now) const
{
	for (const auto &[id, message] : messages) {
		for (const auto &entry : message.fields) {
			if (name == entry.name) {
				const char *quality = !entry.until ? "MISSING" : now >= entry.until ? "STALE" :
					entry.valid ? "VALID" : "INVALID";
				std::ostringstream out;
				out << "SIGNAL " << name << " quality=" << quality << " value="
				    << (entry.valid && now < entry.until ? entry.value : entry.fallback);
				return out.str();
			}
		}
	}
	return {};
}

void Database::invalidate()
{
	for (auto &[id, message] : messages) {
		for (auto &entry : message.fields) {
			entry.until = 0;
		}
	}
}
}
