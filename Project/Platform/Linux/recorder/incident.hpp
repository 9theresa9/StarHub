#pragma once
#include "Platform/Linux/os/settings.hpp"
#include "RTE/ports.hpp"
#include <atomic>
#include <string_view>
#include <vector>
#include <zlib.h>

namespace cp::host {
/** @brief 写线程独占的事件窗口，保留原始 CSV 行，独立于常规分段轮转。 */
class Incident {
	struct Row {
		Millis at;
		unsigned size;
		char data[300];
	};
	const RecorderConfig &config;
	const int dir;
	const std::string_view header;
	std::vector<Row> rows;
	std::size_t first = 0, used = 0;
	std::optional<Millis> lost;
	Millis deadline = 0;
	std::string base, temporary;
	gzFile stream = nullptr;
	int fd = -1;
	bool truncated = false;
	unsigned reasons = 0;
	void discard_old(Millis at);
	bool write(std::string_view data);
	void close_clip(bool partial, bool valid);
public:
	std::atomic_uint64_t triggers{}, clips{}, evicted{}, errors{};
	Incident(const RecorderConfig &cfg, int directory, std::string_view title)
		: config(cfg), dir(directory), header(title), rows(cfg.event_frames) {}
	static Millis now();
	void gap(Millis at);
	void expire(Millis at);
	void finish(Millis at);
	void frame(Millis at, std::string_view row);
	bool trigger(Trigger reason, Millis at);
};
}
