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
/** @brief 判断恢复候选文件是否存在。
 * @param[in] path 主文件或待发布文件
 * @return 仅文件不存在时返回假，其他异常终止恢复
 */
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

/** @brief 取得用于同步目录项的描述符。
 * @param[in] path 目标文件路径
 * @return 由调用者独占的目录描述符
 */
static Fd open_parent(const std::string &path)
{
	const auto folder = std::filesystem::path(path).parent_path();
	return Fd(open(folder.empty() ? "." : folder.c_str(), O_DIRECTORY | O_RDONLY | O_CLOEXEC));
}

/** @brief 把已同步的临时版本替换为主文件并同步目录。
 * @param[in] pending 恢复候选路径
 * @param[in] path 主文件路径
 * @param[in] dir 主文件所在目录
 */
static void publish(const std::string &pending, const std::string &path, const Fd &dir)
{
	if (rename(pending.c_str(), path.c_str()) || fsync(dir.get())) {
		throw std::runtime_error("cannot publish checkpoint");
	}
}

/** @brief 检查以太网候选密钥是否与存档共用。
 * @param[in] candidate 待安装的密钥
 * @return 与已配置的存档密钥相同时返回真
 */
bool Storage::uses_key(const bsw::Key &candidate) const
{
	return key && sodium_memcmp(key->data(), candidate.data(), crypto_auth_KEYBYTES) == 0;
}

/** @brief 独占存档并校验设备绑定、认证块及恢复序号。
 * @param[in,out] state 待恢复的持久状态
 * @param[in] settings 存储和通信配置
 * @note 诊断块通过校验后才允许发布恢复文件
 */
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

/** @brief 单写者取得完整状态，后续变更独立标脏。
 * @return 与本代提交绑定的不可变编码
 */
std::string Storage::capture()
{
	auto data = memory.encode();
	memory.changed = false;
	return data;
}

/** @brief 仅已同步且发布为 pending 的文件参与重启恢复。
 * @param[in] snapshot 从调度线程移交的一致状态
 * @throws std::runtime_error 写入、同步或原子发布失败
 * @note 不读取活动内存，路径、密钥及绑定在启动结束后只读。
 */
void Storage::persist(const std::string &snapshot) const
{
	auto block = bsw::protect(binding + snapshot, key ? &*key : nullptr);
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
}
}
