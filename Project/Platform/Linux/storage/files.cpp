#include "Platform/Linux/storage/files.hpp"
#include "Platform/Linux/os/fd.hpp"
#include <cerrno>
#include <cstdint>
#include <fcntl.h>
#include <stdexcept>
#include <sys/stat.h>
#include <unistd.h>

namespace cp::host {
/** @brief 只接受非空普通文件。
 * @param[in] file 已打开的文件
 * @return 当前文件属性
 */
static struct stat metadata(const Fd &file)
{
	struct stat info{};
	if (fstat(file.get(), &info) || !S_ISREG(info.st_mode) || info.st_size < 1) {
		throw std::runtime_error("invalid input file");
	}
	return info;
}

/** @brief 读满给定区域，遇到提前结束则报错。
 * @param[in] file 输入文件
 * @param[out] buffer 目标字节区间
 */
static void read_exact(const Fd &file, std::span<std::byte> buffer)
{
	while (!buffer.empty()) {
		const auto count = read(file.get(), buffer.data(), buffer.size());
		if (count == -1 && errno == EINTR) {
			continue;
		}
		if (count <= 0) {
			throw std::runtime_error("short read");
		}
		buffer = buffer.subspan(static_cast<std::size_t>(count));
	}
}

static constexpr int read_flags = O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK;

/** @brief 限制输入大小并禁止跟随末级符号链接。
 * @param[in] name 文件路径
 * @param[in] limit 字节上限
 * @return 包含全部文件内容的字节串
 */
std::string load_file(const char *name, std::size_t limit)
{
	Fd file(open(name, read_flags));
	const auto size = static_cast<std::uintmax_t>(metadata(file).st_size);
	if (size > limit) {
		throw std::runtime_error("input file too large");
	}
	std::string content(static_cast<std::size_t>(size), 0);
	read_exact(file, std::as_writable_bytes(std::span(content)));
	return content;
}

/** @brief 只从当前用户的私有文件直接读入密钥缓冲区。
 * @param[in] name 密钥文件路径
 * @param[out] destination 长度必须等于文件字节数
 */
void load_secret(const char *name, std::span<unsigned char> destination)
{
	Fd file(open(name, read_flags));
	const auto info = metadata(file);
	if (info.st_uid != geteuid() || (info.st_mode & 077) ||
	    static_cast<std::uintmax_t>(info.st_size) != destination.size()) {
		throw std::runtime_error("invalid key length or permissions");
	}
	read_exact(file, std::as_writable_bytes(destination));
}
}
