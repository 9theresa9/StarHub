#include "BSW/Diagnostics/dem.hpp"
#include <charconv>
#include <stdexcept>

namespace cp::bsw {
unsigned Dem::status(Fault fault) const
{
	const auto bit = static_cast<unsigned>(fault);
	return ((current & bit) ? 0x01U : 0U) | ((stored & bit) ? 0x20U : 0U);
}

const EventRecord *Dem::find(unsigned dtc) const
{
	const auto &table = diagnostic_events();
	for (std::size_t i = 0; i < table.size(); ++i) {
		if (table[i].dtc == dtc) {
			return &records[i];
		}
	}
	return nullptr;
}

/** @brief 只在故障上升沿更新次数和最近冻结帧。返回是否需要写 NvM。 */
bool Dem::set(Fault fault, bool failed, const FreezeFrame &snapshot)
{
	const auto bit = static_cast<unsigned>(fault);
	if (!failed) {
		current &= ~bit;
		return false;
	}
	if (current & bit) {
		return false;
	}
	const auto &table = diagnostic_events();
	for (std::size_t i = 0; i < table.size(); ++i) {
		if (table[i].source == fault) {
			current |= bit;
			stored |= bit;
			auto &entry = records[i];
			if (entry.occurrences < EventRecord::max_occurrences) {
				++entry.occurrences;
			}
			entry.last = snapshot;
			return true;
		}
	}
	throw std::logic_error("unconfigured diagnostic event");
}

bool Dem::clear_recovered()
{
	if (current == stored) {
		return false;
	}
	const auto &table = diagnostic_events();
	for (std::size_t i = 0; i < table.size(); ++i) {
		if (!(current & static_cast<unsigned>(table[i].source))) {
			records[i] = {};
		}
	}
	stored = current;
	return true;
}

std::string Dem::encode() const
{
	std::string data;
	const auto &table = diagnostic_events();
	for (std::size_t i = 0; i < table.size(); ++i) {
		const auto &entry = records[i];
		if (entry.occurrences == 0) {
			continue;
		}
		const auto &f = entry.last;
		data += std::to_string(table[i].dtc) + " " + std::to_string(entry.occurrences) + " " +
			std::to_string(f.time_ms) + " " + std::to_string(f.mode) + " " +
			std::to_string(f.supply_mv) + " " + std::to_string(f.speed) + " " +
			std::to_string(f.soc) + "\n";
	}
	return data;
}

template<typename T>
static T read_number(std::string_view &data, char delimiter = ' ')
{
	const auto end = data.find(delimiter);
	if (end == data.npos || end == 0) {
		throw std::runtime_error("incomplete diagnostic record");
	}
	T result{};
	auto [ptr, ec] = std::from_chars(data.data(), data.data() + end, result);
	if (ec != std::errc{} || ptr != data.data() + end) {
		throw std::runtime_error("invalid diagnostic field");
	}
	data.remove_prefix(end + 1);
	return result;
}

/** @brief 重启后只恢复历史标记，当前故障须由监测器重新报告。 */
void Dem::restore(std::string_view block)
{
	Dem restored;
	const auto &table = diagnostic_events();
	while (!block.empty()) {
		const auto dtc = read_number<unsigned>(block);
		std::size_t i = 0;
		while (i < table.size() && table[i].dtc != dtc) {
			++i;
		}
		if (i == table.size() || restored.records[i].occurrences) {
			throw std::runtime_error("unknown or duplicate DTC");
		}
		auto &entry = restored.records[i];
		entry.occurrences = read_number<unsigned>(block);
		auto &f = entry.last;
		f.time_ms = read_number<Millis>(block);
		f.mode = read_number<unsigned>(block);
		f.supply_mv = read_number<int>(block);
		f.speed = read_number<int>(block);
		f.soc = read_number<int>(block, '\n');
		if (!entry.occurrences || entry.occurrences > EventRecord::max_occurrences || f.mode > 2 ||
		    f.supply_mv < 0 || f.supply_mv > 30000 || f.speed < -1 || f.speed > 30000 ||
		    f.soc < -1 || f.soc > 100) {
			throw std::runtime_error("diagnostic value out of range");
		}
		restored.stored |= static_cast<unsigned>(table[i].source);
	}
	*this = restored;
}
}
