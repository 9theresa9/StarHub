#include "Platform/Linux/storage/route_store.hpp"
#include "Platform/Linux/storage/files.hpp"
#include <cerrno>
#include <cstdlib>
#include <filesystem>
#include <fcntl.h>
#include <stdexcept>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>
#include <zlib.h>

namespace cp::host {
/** @brief 检查状态文件，拒绝链接、共享写权限及不明所有者。
 * @param[in] path 本实例专用快照路径
 * @return 不存在时返回假
 */
static bool snapshot_exists(const std::string &path)
{
	struct stat info{};
	if (lstat(path.c_str(), &info) < 0) {
		if (errno == ENOENT) {
			return false;
		}
		throw std::runtime_error("cannot inspect route snapshot");
	}
	if (!S_ISREG(info.st_mode) || info.st_uid != geteuid() || info.st_nlink != 1 || (info.st_mode & 077)) {
		throw std::runtime_error("unsafe route snapshot");
	}
	return true;
}

/** @brief 将候选路径和完整规则一起校验，防止不同车型误共用状态。
 * @note 仅命名规则绑定目录，防止重启后同名报文静默改指其他 ID。数字规则沿用旧校验。
 * @param[in] text 原始规则
 * @return 版本及意外损坏检测码，不提供签名认证
 */
std::string RouteStore::header(const std::string &text) const
{
	auto data = source + '\0' + text;
	if (text.find('@') != text.npos) {
		for (const auto &[bus, names] : catalog) {
			for (const auto &[name, frame] : names) {
				data += '\0';
				data += bus;
				data += name + ":" + std::to_string(frame.id) + ":" + std::to_string(frame.length);
			}
		}
	}
	return "STARHUB-ROUTES-1 " + std::to_string(crc32_z(0,
		reinterpret_cast<const Bytef *>(data.data()), data.size())) + "\n";
}

/** @brief 序列化同一快照的发布者，文件锁覆盖整个服务寿命。 */
void RouteStore::acquire()
{
	if (!lock) {
		lock.emplace(open((state + ".lock").c_str(), O_CREAT | O_RDWR | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK, 0600));
		if (flock(lock->get(), LOCK_EX | LOCK_NB) < 0) {
			lock.reset();
			throw std::runtime_error("route snapshot lock unavailable");
		}
	}
}

/** @brief 只恢复完整快照，损坏时不自动退回候选表。
 * @param[in] candidate 候选文件路径
 * @param[in] snapshot 专用状态文件路径
 * @param[in] frames 启动期固定的车型目录，维护线程按同一目录重载
 */
RouteStore::RouteStore(std::string candidate, std::string snapshot, bsw::FrameCatalog frames)
	: source(std::move(candidate)), state(std::move(snapshot)), catalog(std::move(frames))
{
	if (!snapshot_exists(state)) {
		active = load_file(source.c_str(), 65536);
		return;
	}
	acquire();
	const auto block = load_file(state.c_str(), 65600);
	const auto split = block.find('\n');
	if (split == std::string::npos || split > 63) {
		throw std::runtime_error("invalid route snapshot");
	}
	active = block.substr(split + 1);
	if (!block.starts_with(header(active))) {
		throw std::runtime_error("route snapshot checksum mismatch");
	}
	published = true;
}

/** @brief 同目录临时文件同步、原子替换、同步目录。
 * @param[in] text 已通过完整校验的路由配置
 */
void RouteStore::save(const std::string &text)
{
	const auto parent = std::filesystem::path(state).parent_path();
	Fd directory(open(parent.empty() ? "." : parent.c_str(), O_DIRECTORY | O_CLOEXEC | O_RDONLY));
	const auto block = header(text) + text;
	auto temporary = state + ".XXXXXX";
	Fd file(mkostemp(temporary.data(), O_CLOEXEC));
	try {
		std::size_t offset = 0;
		while (offset < block.size()) {
			const auto count = write(file.get(), block.data() + offset, block.size() - offset);
			if (count < 0 && errno == EINTR) {
				continue;
			}
			if (count <= 0) {
				throw std::runtime_error("route snapshot write failed");
			}
			offset += static_cast<std::size_t>(count);
		}
		check(fsync(file.get()));
		check(rename(temporary.c_str(), state.c_str()));
	} catch (...) {
		unlink(temporary.c_str());
		throw;
	}
	syncing = true;
	check(fsync(directory.get()));
	syncing = false;
	published = true;
}

/** @brief 首次发布基线，其他实例抢先发布时拒绝覆盖。 */
void RouteStore::activate()
{
	if (!published) {
		acquire();
		if (snapshot_exists(state)) {
			throw std::runtime_error("route snapshot changed during startup");
		}
		save(active);
	}
}

/** @brief 先准备全部内存及校验接线，再持久化并向事件线程移交。
 * @param[in] isotp 是否保留本机诊断通道
 * @return 已提交的切换计划，校验不通过时返回空
 */
std::unique_ptr<bsw::PduR::Prepared> RouteStore::commit(bool isotp)
{
	activate();
	auto text = load_file(source.c_str(), 65536);
	bsw::RouteTable next(text, catalog);
	if (!bsw::RouteTable(active, catalog).compatible(next) || (isotp && !next.allows_isotp())) {
		return {};
	}
	auto plan = std::make_unique<bsw::PduR::Prepared>(std::move(next));
	save(text);
	active.swap(text);
	return plan;
}
}
