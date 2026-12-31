#pragma once
#include "BSW/Diagnostics/dem.hpp"
#include "BSW/Storage/nvm.hpp"
#include "BSW/System/journal.hpp"
#include "BSW/System/wdgm.hpp"
#include <functional>
#include <utility>

namespace cp {
/** @brief 管理诊断快照、故障边沿与看门狗状态，文件日志只接收边沿。 */
class FaultManager {
	bsw::NvM &memory;
	bsw::Dem dem;
	bsw::Journal journal;
	bsw::WdgM watchdog;
	std::function<void(Millis, Fault, bool)> sink;
	void save();
public:
	explicit FaultManager(bsw::NvM &state);
	void connect(std::function<void(Millis, Fault, bool)> consumer) { sink = std::move(consumer); }
	void report(Fault fault, bool active, const bsw::FreezeFrame &snapshot);
	void clear();
	bool check(Millis gap);
	const bsw::Dem &diagnostics() const { return dem; }
	const bsw::Journal &trace() const { return journal; }
	const bsw::WdgM &health() const { return watchdog; }
};
}
