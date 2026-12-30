#pragma once
#include "RTE/ports.hpp"
#include <array>

namespace cp::bsw {
/** @brief 单写者故障边沿日志，固定容量，禁止加入位置、报文内容或密钥。 */
class Journal {
	struct Entry {
		Millis ms;
		Fault fault;
		bool active;
	};
	std::array<Entry, 32> entries{};
	std::size_t first = 0, used = 0;
	std::uint64_t overwritten = 0;
public:
	void append(Millis ms, Fault fault, bool active)
	{
		entries[(first + used) % entries.size()] = {ms, fault, active};
		if (used == entries.size()) {
			first = (first + 1) % entries.size();
			++overwritten;
		} else {
			++used;
		}
	}
	std::uint64_t lost() const { return overwritten; }

	template<class Consumer>
	void visit(Consumer consume) const
	{
		for (std::size_t i = 0; i < used; ++i) {
			const auto &entry = entries[(first + i) % entries.size()];
			consume(entry.ms, entry.fault, entry.active);
		}
	}
};
}
