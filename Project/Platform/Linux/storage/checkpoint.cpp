#include "Platform/Linux/storage/checkpoint.hpp"
#include "Platform/Linux/storage/files.hpp"
#include "Platform/Linux/os/settings.hpp"
#include <cerrno>
#include <sodium.h>
#include <cstdlib>
#include <fcntl.h>
#include <filesystem>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#include <stdexcept>
#include <utility>

namespace cp::host {
static bool exists(const std::string &path)
{
	struct stat st{};
	if (lstat(path.c_str(), &st) == 0) {
		if (!S_ISREG(st.st_mode)) {
			throw std::runtime_error("invalid checkpoint type");
		}
		return true;
	}
	if (errno != ENOENT) {
		throw std::runtime_error("cannot inspect checkpoint");
	}
	return false;
}

static Fd open_parent(const std::string &path)
{
	const auto folder = std::filesystem::path(path).parent_path();
	return Fd(open(folder.empty() ? "." : folder.c_str(), O_DIRECTORY | O_RDONLY | O_CLOEXEC));
}

static void publish(const std::string &pending, const std::string &path, const Fd &dir)
{
	if (rename(pending.c_str(), path.c_str()) || fsync(dir.get())) {
		throw std::runtime_error("cannot publish checkpoint");
	}
}

bool Storage::uses_key(const bsw::Key &candidate) const
{
	return key && sodium_memcmp(key->data(), candidate.data(), crypto_auth_KEYBYTES) == 0;
}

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
	if (settings.communication) {
		// 保留历史快照前缀。队列绑定逻辑设备，切换传输后继续等待同一队头的回执。
		binding = "CLOUD1 " + settings.communication->device + "\n";
	}
	pending = path + ".pending";
	recovering = exists(pending);
	auto read_snapshot = [&](const std::string &file) {
		auto data = bsw::unprotect(load_file(file.c_str(), 65536), key ? &*key : nullptr);
		if (!data.starts_with(binding)) {
			throw std::runtime_error("outbox device mismatch");
		}
		data.erase(0, binding.size());
		return data;
	};
	if (recovering) {
		memory.restore(read_snapshot(pending));
	}
	if (exists(path)) {
		bsw::NvM previous;
		previous.restore(read_snapshot(path));
		if (!recovering) {
			memory = std::move(previous);
		} else if (memory.command_id < previous.command_id || memory.sequence < previous.sequence ||
			   memory.sequence - memory.pending.size() < previous.sequence - previous.pending.size()) {
			throw std::runtime_error("stale pending checkpoint");
		}
	}
}

/** @brief RTE 校验诊断块之后才允许补完上一次中断的原子替换。 */
void Storage::finish_recovery()
{
	if (recovering) {
		publish(pending, path, open_parent(path));
		recovering = false;
	}
}

/** @brief 仅已同步且发布为 pending 的文件参与重启恢复。随机临时文件不参与选举。 */
void Storage::commit() const
{
	if (!memory.changed || path.empty()) {
		return;
	}
	auto block = bsw::protect(binding + memory.encode(), key ? &*key : nullptr);
	const auto dir = open_parent(path);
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
	if (fsync(fd.get()) || rename(tmp.c_str(), pending.c_str())) {
		unlink(tmp.c_str());
		throw std::runtime_error("checkpoint commit failed");
	}
	if (fsync(dir.get())) {
		throw std::runtime_error("directory sync failed");
	}
	publish(pending, path, dir);
	memory.changed = false;
}
}
