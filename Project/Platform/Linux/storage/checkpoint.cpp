#include "Platform/Linux/storage/checkpoint.hpp"
#include "Platform/Linux/storage/files.hpp"
#include "Platform/Linux/os/settings.hpp"
#include <cerrno>
#include <cstdlib>
#include <fcntl.h>
#include <filesystem>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#include <stdexcept>

namespace cp::host {
Storage::Storage(bsw::NvM &state, const Settings &settings) : memory(state)
{
	bsw::crypto_init();
	if (!settings.outbox) {
		return;
	}
	path = *settings.outbox;
	if (path.empty()) {
		throw std::runtime_error("empty outbox path");
	}
	if (settings.key_file) {
		load_secret(settings.key_file->c_str(), key.emplace().bytes());
	} else if (settings.backend != Backend::replay) {
		throw std::runtime_error("live persistence requires NCU_KEY_FILE");
	}
	lock.emplace(open((path + ".lock").c_str(), O_CREAT | O_RDWR | O_CLOEXEC | O_NOFOLLOW, 0600));
	if (flock(lock->get(), LOCK_EX | LOCK_NB)) {
		throw std::runtime_error("outbox already in use");
	}
	struct stat st{};
	if (lstat(path.c_str(), &st) == 0) {
		memory.restore(bsw::unprotect(load_file(path.c_str(), 65536), key ? &*key : nullptr));
	} else if (errno != ENOENT) {
		throw std::runtime_error("cannot inspect outbox");
	}
}

/** @brief 同目录独占临时文件，先同步内容，原子替换后再同步父目录。 */
void Storage::commit() const
{
	if (!memory.changed || path.empty()) {
		return;
	}
	auto block = bsw::protect(memory.encode(), key ? &*key : nullptr);
	auto folder = std::filesystem::path(path).parent_path();
	Fd dir(open(folder.empty() ? "." : folder.c_str(), O_DIRECTORY | O_RDONLY | O_CLOEXEC));
	auto tmp = path + ".XXXXXX";
	Fd fd(mkostemp(tmp.data(), O_CLOEXEC));
	std::size_t used = 0;
	while (used < block.size()) {
		auto n = write(fd.get(), block.data() + used, block.size() - used);
		if (n == -1 && errno == EINTR) {
			continue;
		}
		if (n <= 0) {
			unlink(tmp.c_str());
			throw std::runtime_error("checkpoint write failed");
		}
		used += static_cast<std::size_t>(n);
	}
	if (fsync(fd.get()) || rename(tmp.c_str(), path.c_str())) {
		unlink(tmp.c_str());
		throw std::runtime_error("checkpoint commit failed");
	}
	if (fsync(dir.get())) {
		throw std::runtime_error("directory sync failed");
	}
	memory.changed = false;
}
}
