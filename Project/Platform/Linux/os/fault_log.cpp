#include "Platform/Linux/os/fault_log.hpp"
#include <cerrno>
#include <cstdio>
#include <fcntl.h>
#include <stdexcept>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

namespace cp::host {
FaultLog::FaultLog(const char *folder)
	: directory(open(folder, O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC | O_RDONLY))
{
	struct stat info{};
	if (fstat(directory.get(), &info) || info.st_uid != geteuid() || (info.st_mode & 077) ||
	    flock(directory.get(), LOCK_EX | LOCK_NB)) {
		throw std::runtime_error("log directory must be private and exclusive");
	}
	writer = std::jthread([this] {
		while (auto entry = queue.pop()) {
			if (!write_entry(*entry)) {
				++dropped;
			}
		}
	});
}

FaultLog::~FaultLog()
{
	queue.close();
	// writer 是最后声明的成员，先于队列和目录析构并等待线程退出。
}

void FaultLog::post(Millis ms, Fault fault, bool active)
{
	if (!queue.push({ms, fault, active})) {
		++dropped;
	}
}

/** @brief 只记录事件边沿。当前文件上限 64 KiB，保留一份上轮文件。 */
bool FaultLog::write_entry(const Entry &entry) const
{
	constexpr auto name = "faults.log";
	const int dir = directory.get();
	char row[96];
	const int size = std::snprintf(row, sizeof(row), "%s ms=%llu bit=%u active=%d\n",
		entry.active ? "WARN" : "INFO", static_cast<unsigned long long>(entry.ms),
		static_cast<unsigned>(entry.fault), entry.active ? 1 : 0);
	if (size <= 0 || static_cast<std::size_t>(size) >= sizeof(row)) {
		return false;
	}
	struct stat info{};
	if (fstatat(dir, name, &info, AT_SYMLINK_NOFOLLOW) == 0) {
		if (!S_ISREG(info.st_mode) || info.st_nlink != 1 || info.st_uid != geteuid() ||
		    (info.st_mode & 077)) {
			return false;
		}
		if (info.st_size > 65536 - size && renameat(dir, name, dir, "faults.log.1")) {
			return false;
		}
	} else if (errno != ENOENT) {
		return false;
	}
	int raw = openat(dir, name, O_WRONLY | O_APPEND | O_CREAT | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC, 0600);
	if (raw < 0) {
		return false;
	}
	Fd file(raw);
	int offset = 0;
	while (offset < size) {
		const auto n = write(file.get(), row + offset, static_cast<std::size_t>(size - offset));
		if (n < 0 && errno == EINTR) {
			continue;
		}
		if (n <= 0) {
			return false;
		}
		offset += static_cast<int>(n);
	}
	return true;
}
}
