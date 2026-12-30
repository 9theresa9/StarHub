#include "Platform/Linux/recorder/incident.hpp"
#include <chrono>
#include <cstring>
#include <fcntl.h>
#include <unistd.h>

namespace cp::host {
Millis Incident::now()
{
	using namespace std::chrono;
	return static_cast<Millis>(duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}

void Incident::discard_old(Millis at)
{
	while (used && rows[first].at + config.pre_ms < at) {
		first = (first + 1) % rows.size();
		--used;
	}
}

/** @brief 完成 gzip 尾部及文件同步后才发布。已有文件绝不覆盖。 */
void Incident::close_clip(bool partial, bool valid)
{
	if (!stream) {
		return;
	}
	if (gzclose(stream) != Z_OK || fdatasync(fd)) {
		valid = false;
	}
	stream = nullptr;
	if (close(fd)) {
		valid = false;
	}
	fd = -1;
	if (reasons & 1U) {
		base += "-manual";
	}
	if (reasons & 2U) {
		base += "-impact";
	}
	if (reasons & 4U) {
		base += "-sos";
	}
	const auto name = base + (partial || truncated ? "-partial" : "") + ".csv.gz";
	if (valid && !linkat(dir, temporary.c_str(), dir, name.c_str(), 0)) {
		++clips;
	} else {
		++errors;
	}
	if (unlinkat(dir, temporary.c_str(), 0) || fsync(dir)) {
		++errors;
	}
}

void Incident::expire(Millis at)
{
	if (at > deadline) {
		close_clip(false, true);
	}
}

void Incident::finish(Millis at)
{
	close_clip(at < deadline, true);
}

bool Incident::write(std::string_view data)
{
	const auto count = gzwrite(stream, data.data(), static_cast<unsigned>(data.size()));
	if (count <= 0 || static_cast<std::size_t>(count) != data.size()) {
		close_clip(true, false);
		return false;
	}
	return true;
}

void Incident::gap(Millis at)
{
	lost = at;
	if (stream) {
		truncated = true;
	}
}

void Incident::frame(Millis at, std::string_view row)
{
	expire(at);
	if (rows.empty() || row.size() > sizeof(Row::data)) {
		gap(at);
		++errors;
		return;
	}
	if (stream) {
		write(row);
	}
	discard_old(at);
	if (used == rows.size()) {
		lost = rows[first].at;
		first = (first + 1) % rows.size();
		--used;
		++evicted;
	}
	auto &slot = rows[(first + used) % rows.size()];
	slot.at = at;
	slot.size = static_cast<unsigned>(row.size());
	std::memcpy(slot.data, row.data(), row.size());
	++used;
}

bool Incident::trigger(Trigger reason, Millis at)
{
	expire(at);
	const auto flag = reason == Trigger::manual ? 1U : reason == Trigger::impact ? 2U : 4U;
	++triggers;
	deadline = at + config.post_ms;
	if (stream) {
		reasons |= flag;
		return true;
	}
	reasons = flag;
	discard_old(at);
	truncated = lost && *lost + config.pre_ms >= at;
	using namespace std::chrono;
	const auto stamp = duration_cast<nanoseconds>(system_clock::now().time_since_epoch()).count();
	base = "ncu-event-" + std::to_string(stamp) + "-" + std::to_string(at);
	temporary = base + ".part";
	fd = openat(dir, temporary.c_str(), O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC | O_WRONLY, 0600);
	if (fd < 0) {
		++errors;
		return false;
	}
	const int copy = fcntl(fd, F_DUPFD_CLOEXEC, 0);
	stream = copy < 0 ? nullptr : gzdopen(copy, "wb1");
	if (!stream) {
		if (copy >= 0) {
			close(copy);
		}
		close(fd);
		fd = -1;
		unlinkat(dir, temporary.c_str(), 0);
		++errors;
		return false;
	}
	if (!write(header)) {
		return false;
	}
	for (std::size_t i = 0; i < used; ++i) {
		const auto &row = rows[(first + i) % rows.size()];
		if (!write({row.data, row.size})) {
			return false;
		}
	}
	return true;
}
}
