#include "Platform/Linux/recorder/recorder.hpp"
#include <cerrno>
#include <cstdio>
#include <fcntl.h>
#include <linux/can/raw.h>
#include <net/if.h>
#include <stdexcept>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

namespace cp::host {
static constexpr std::string_view header =
	"time,clock,ifindex,channel,direction,id,extended,kind,dlc,length,fd_flags,data\n";

static std::string segment(unsigned index)
{
	return "ncu-can-" + std::to_string(index) + ".csv";
}

static bool write_all(int fd, std::string_view row)
{
	while (!row.empty()) {
		const auto n = write(fd, row.data(), row.size());
		if (n < 0 && errno == EINTR) {
			continue;
		}
		if (n <= 0) {
			return false;
		}
		row.remove_prefix(static_cast<std::size_t>(n));
	}
	return true;
}

static void validate(int dir, unsigned index)
{
	const int raw = openat(dir, segment(index).c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
	if (raw < 0 && errno == ENOENT) {
		return;
	}
	Fd fd(raw);
	struct stat info{};
	char prefix[header.size()];
	if (fstat(raw, &info) || !S_ISREG(info.st_mode) || info.st_uid != geteuid() || info.st_nlink != 1 ||
	    (info.st_mode & 077) || read(raw, prefix, sizeof(prefix)) != static_cast<ssize_t>(sizeof(prefix)) ||
	    std::string_view(prefix, sizeof(prefix)) != header) {
		throw std::runtime_error("unsafe CAN recording segment");
	}
}

void Recorder::rotate()
{
	const int dir = directory.get();
	if (file) {
		check(fdatasync(file->get()));
		file.reset();
	}
	std::string name;
	if (cfg.files == 0) {
		name = archive + std::to_string(written.load() ? rotations.load() + 1 : 0) + ".csv";
	} else {
		for (unsigned i = cfg.files - 1; i > 0; --i) {
			const auto old = segment(i - 1);
			if (renameat(dir, old.c_str(), dir, segment(i).c_str()) && errno != ENOENT) {
				throw std::runtime_error("cannot rotate CAN recording");
			}
		}
		name = segment(0);
	}
	file.emplace(openat(dir, name.c_str(), O_CREAT | O_EXCL | O_WRONLY | O_CLOEXEC | O_NOFOLLOW, 0600));
	if (!write_all(file->get(), header)) {
		throw std::runtime_error("cannot write CAN recording header");
	}
	check(fdatasync(file->get()));
	check(fsync(dir));
	bytes = header.size();
	if (written.load()) {
		++rotations;
	}
}

Recorder::Recorder(const RecorderConfig &config, bool live)
	: cfg(config), directory(open(cfg.folder.c_str(), O_DIRECTORY | O_NOFOLLOW | O_RDONLY | O_CLOEXEC)),
	  incident(cfg, directory.get(), header)
{
	struct stat info{};
	const int dir = directory.get();
	if (fstat(dir, &info) || info.st_uid != geteuid() || (info.st_mode & 077) ||
	    flock(dir, LOCK_EX | LOCK_NB)) {
		throw std::runtime_error("CAN recording directory must be private and exclusive");
	}
	if (!cfg.files) {
		const auto stamp = std::chrono::system_clock::now().time_since_epoch();
		archive = "ncu-archive-" + std::to_string(std::chrono::duration_cast<std::chrono::nanoseconds>(stamp).count()) + "-";
	}
	for (unsigned i = 0; i < cfg.files; ++i) {
		validate(dir, i);
	}
	if (live) {
		const int fd = input.emplace(socket(PF_CAN, SOCK_RAW | SOCK_NONBLOCK | SOCK_CLOEXEC, CAN_RAW)).get();
		const int yes = 1, capacity = 4 * 1024 * 1024;
		const can_err_mask_t mask = CAN_ERR_MASK;
		check(setsockopt(fd, SOL_CAN_RAW, CAN_RAW_FD_FRAMES, &yes, sizeof(yes)));
		check(setsockopt(fd, SOL_CAN_RAW, CAN_RAW_ERR_FILTER, &mask, sizeof(mask)));
		check(setsockopt(fd, SOL_SOCKET, SO_TIMESTAMPNS, &yes, sizeof(yes)));
		check(setsockopt(fd, SOL_SOCKET, SO_RXQ_OVFL, &yes, sizeof(yes)));
		check(setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &capacity, sizeof(capacity)));
		sockaddr_can any{};
		any.can_family = AF_CAN;
		check(bind(fd, reinterpret_cast<sockaddr *>(&any), sizeof(any)));
	}
	if (input) {
		reader = std::jthread([this](std::stop_token stop) { capture(stop); });
		writer = std::jthread([this] { store(); });
	}
}

static unsigned dlc(const canfd_frame &frame, bool fd)
{
	if (!fd) {
		return frame.len == 8 && frame.__res1 >= 9 && frame.__res1 <= 15 ? frame.__res1 : frame.len;
	}
	static constexpr unsigned lengths[]{0,1,2,3,4,5,6,7,8,12,16,20,24,32,48,64};
	unsigned code = 0;
	while (code < 15 && lengths[code] < frame.len) {
		++code;
	}
	return code;
}

bool Recorder::append(const Entry &entry)
{
	const auto &frame = entry.frame;
	const auto id = frame.can_id;
	const bool error = id & CAN_ERR_FLAG;
	const bool remote = id & CAN_RTR_FLAG;
	char bench_name[]{entry.channel, 0};
	if (entry.index && entry.index != last_index) {
		if (if_indextoname(static_cast<unsigned>(entry.index), last_name)) {
			last_index = entry.index;
		} else {
			last_name[0] = '?';
			last_name[1] = 0;
			last_index = -1;
		}
		for (char &c : last_name) {
			if (c && !((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') ||
			    (c >= 'A' && c <= 'Z') || c == '_' || c == '.' || c == '-')) {
				c = '_';
			}
		}
	}
	char row[300];
	const auto n = std::snprintf(row, sizeof(row), "%llu,%s,%d,%s,%s,%08X,%u,%s,%u,%u,%u,",
		static_cast<unsigned long long>(entry.ns), entry.channel ? "virtual_ms" : "realtime_ns",
		entry.index, entry.index ? last_name : bench_name, entry.tx ? "TX" : "RX", id & CAN_EFF_MASK, (id & CAN_EFF_FLAG) ? 1U : 0U,
		error ? "ERR" : remote ? "RTR" : entry.fd ? "FD" : "CAN", dlc(frame, entry.fd),
		static_cast<unsigned>(frame.len), entry.fd ? static_cast<unsigned>(frame.flags) : 0U);
	if (n <= 0 || static_cast<std::size_t>(n) + 129 > sizeof(row)) {
		return false;
	}
	auto size = static_cast<std::size_t>(n);
	if (!remote) {
		for (unsigned i = 0; i < frame.len; ++i) {
			row[size++] = "0123456789ABCDEF"[frame.data[i] >> 4U];
			row[size++] = "0123456789ABCDEF"[frame.data[i] & 15U];
		}
	}
	row[size++] = '\n';
	if (cfg.event_frames) {
		incident.frame(entry.at, {row, size});
	}
	if (!file || bytes + size > cfg.limit) {
		rotate();
	}
	if (!write_all(file->get(), {row, size})) {
		return false;
	}
	bytes += size;
	++written;
	return true;
}

void Recorder::store()
{
	using Clock = std::chrono::steady_clock;
	auto sync = Clock::now() + std::chrono::seconds(1);
	bool failed = false;
	bool drained = false;
	bool dirty = false;
	std::uint64_t losses = 0;
	while (!drained) {
		auto entry = queue.pop_until(sync, drained);
		const bool due = Clock::now() >= sync;
		if (due) {
			sync = Clock::now() + std::chrono::seconds(1);
		}
		try {
			if (cfg.event_frames) {
				const auto total = dropped.load() + kernel_lost.load() + errors.load();
				if (losses != total || failed) {
					incident.gap(entry ? entry->at : Incident::now());
					losses = total;
				}
			}
			if (!entry && !drained) {
				incident.expire(Incident::now());
			} else if (entry && entry->trigger != Trigger::none) {
				incident.trigger(entry->trigger, entry->at);
			} else if (entry) {
				if (failed || !append(*entry)) {
					failed = true;
					++errors;
				} else {
					dirty = true;
				}
			}
			if (due && dirty) {
				check(fdatasync(file->get()));
				dirty = false;
			}
		} catch (const std::exception &) {
			failed = true;
			++errors;
		}
	}
	if (file && fdatasync(file->get())) {
		++errors;
	}
}
}
