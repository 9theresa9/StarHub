#include "Platform/Linux/os/fault_log.hpp"
#include "Platform/Linux/os/thread.hpp"
#include <cerrno>
#include <cstdio>
#include <fcntl.h>
#include <stdexcept>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

namespace cp::host {
/** @brief 独占私有日志目录后启动写线程。
 * @param[in] folder 当前用户拥有的目录
 */
FaultLog::FaultLog(const char *folder)
	: directory(open(folder, O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC | O_RDONLY))
{
	struct stat info{};
	if (fstat(directory.get(), &info) || info.st_uid != geteuid() || (info.st_mode & 077) ||
	    flock(directory.get(), LOCK_EX | LOCK_NB)) {
		throw std::runtime_error("log directory must be private and exclusive");
	}
	writer = std::jthread([this] {
		name_thread("sh-log");
		while (auto entry = queue.pop()) {
			if (!write_entry(*entry)) {
				++dropped;
			}
		}
	});
}

/** @brief 停止接受日志，在目录释放前等待线程排空队列。 */
FaultLog::~FaultLog()
{
	queue.close();
	// writer 是最后声明的成员，先于队列和目录析构并等待线程退出。
}

/** @brief 只投递故障边沿，队满累计丢失数。
 * @param[in] ms 启动后毫秒数
 * @param[in] fault 故障位
 * @param[in] active 当前故障状态
 */
void FaultLog::post(Millis ms, Fault fault, bool active)
{
	if (!queue.push({ms, fault, active})) {
		++dropped;
	}
}

/** @brief 审计只接收固定枚举与执行结果，不接收命令原文或密钥。
 * @param[in] ms 单调毫秒
 * @param[in] action 受控维护操作
 * @param[in] accepted 操作是否获准
 */
void FaultLog::audit(Millis ms, AuditAction action, bool accepted)
{
	if (!queue.push({ms, action, accepted})) {
		++dropped;
	}
}

/** @brief 周期采样模块状态。状态边沿立即入队，持续异常的数值变化每秒至多一条。
 * @param[in] ms 单调毫秒
 * @param[in] module 监测模块
 * @param[in] degraded 当前是否异常
 * @param[in] value 该模块的诊断计数
 */
void FaultLog::observe(Millis ms, LogModule module, bool degraded, std::uint64_t value)
{
	auto &limit = limits.at(static_cast<std::size_t>(module));
	if (limit.active == degraded) {
		if (!degraded || limit.value == value) {
			return;
		}
		if (ms < limit.next) {
			++suppressed;
			return;
		}
	}
	limit = {degraded, ms + 1000, value};
	if (!queue.push({ms, module, degraded, value})) {
		++dropped;
	}
}

/** @brief 检查日志文件类型、所有者、链接及权限。
 * @param[in] info 目标文件元数据
 * @return 可以追加或轮转时为真
 */
static bool private_log(const struct stat &info)
{
	return S_ISREG(info.st_mode) && info.st_nlink == 1 && info.st_uid == geteuid() && !(info.st_mode & 077);
}

/** @brief 仅由日志线程追加，单文件限制 64 KiB，保留一份轮转文件。
 * @param[in] entry 不含车辆标识与位置的状态变化
 * @return 追加成功时返回真
 */
bool FaultLog::write_entry(const Entry &entry) const
{
	const auto *fault = std::get_if<Fault>(&entry.event);
	const auto *module = std::get_if<LogModule>(&entry.event);
	const auto name = fault ? "faults.log" : module ? "modules.log" : "audit.log";
	const auto backup = fault ? "faults.log.1" : module ? "modules.log.1" : "audit.log.1";
	const int dir = directory.get();
	char row[96];
	const auto ms = static_cast<unsigned long long>(entry.ms);
	int size = 0;
	if (fault) {
		size = std::snprintf(row, sizeof(row), "%s ms=%llu bit=%u active=%d\n",
			entry.state ? "WARN" : "INFO", ms, static_cast<unsigned>(*fault), entry.state ? 1 : 0);
	} else if (module) {
		static constexpr std::array labels{"can", "storage", "communication", "scheduler"};
		size = std::snprintf(row, sizeof(row), "%s ms=%llu module=%s value=%llu\n",
			entry.state ? "WARN" : "INFO", ms, labels.at(static_cast<std::size_t>(*module)),
			static_cast<unsigned long long>(entry.value));
	} else {
		const auto action = std::get<AuditAction>(entry.event);
		const auto label = action == AuditAction::routes ? "routes" :
			action == AuditAction::key ? "key" : "certificate_request";
		size = std::snprintf(row, sizeof(row), "%s ms=%llu action=%s accepted=%d\n",
			entry.state ? "INFO" : "WARN", ms, label, entry.state ? 1 : 0);
	}
	if (size <= 0 || static_cast<std::size_t>(size) >= sizeof(row)) {
		return false;
	}
	struct stat info{};
	if (fstatat(dir, name, &info, AT_SYMLINK_NOFOLLOW) == 0) {
		if (!private_log(info)) {
			return false;
		}
		if (info.st_size > 65536 - size && renameat(dir, name, dir, backup)) {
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
	if (fstat(file.get(), &info) || !private_log(info) || info.st_size > 65536 - size) {
		return false;
	}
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
