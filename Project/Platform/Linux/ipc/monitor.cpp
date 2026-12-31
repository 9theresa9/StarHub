#include "Platform/Linux/ipc/monitor.hpp"
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <memory>
#include <string>
#include <sys/mman.h>
#include <sys/socket.h>
#include <unistd.h>

namespace cp::host {
/** @brief 创建匿名快照，先建立唯一写映射，再禁止新增写映射和改变长度。 */
Monitor::Monitor()
{
	Fd owner(memfd_create("starhub-counters", MFD_CLOEXEC | MFD_ALLOW_SEALING));
	check(ftruncate(owner.get(), static_cast<off_t>(sizeof(Page))));
	const auto path = "/proc/self/fd/" + std::to_string(owner.get());
	reader.emplace(open(path.c_str(), O_RDONLY | O_CLOEXEC));
	void *address = mmap(nullptr, sizeof(Page), PROT_READ | PROT_WRITE, MAP_SHARED, owner.get(), 0);
	if (address == MAP_FAILED) {
		check(-1);
	}
	const int seals = F_SEAL_GROW | F_SEAL_SHRINK | F_SEAL_FUTURE_WRITE | F_SEAL_SEAL;
	if (fcntl(owner.get(), F_ADD_SEALS, seals) < 0) {
		const int error = errno;
		munmap(address, sizeof(Page));
		errno = error;
		check(-1);
	}
	page = std::construct_at(static_cast<Page *>(address));
	(*page)[1].store(1);
}

/** @brief 释放写映射前标记正常停止，读端持有的页面可继续读取。 */
Monitor::~Monitor()
{
	(*page)[11].store(1);
	munmap(page, sizeof(Page));
}

/** @brief 用奇偶代号保护跨字段一致性，读取者只能接受两次代号相等的偶数样本。
 * @param[in] now 进程单调毫秒
 * @param[in] counts 整轮网关计数
 */
void Monitor::publish(Millis now, const GatewayCounts &counts)
{
	auto &words = *page;
	++words[0];
	words[2].store(now);
	words[3].store(counts.rx);
	words[4].store(counts.forwarded);
	words[5].store(counts.failed);
	words[6].store(counts.blocked);
	words[7].store(counts.rejected);
	words[8].store(counts.unmatched);
	words[9].store(counts.observed);
	words[10].store(counts.bad_length);
	++words[0];
}

/** @brief 只在已经核验同 UID 的控制连接上发送描述符，不等待慢客户端。
 * @param[in] peer 顺序包连接
 * @return 完整交付时为真
 */
bool Monitor::share(int peer) const
{
	alignas(cmsghdr) unsigned char control[CMSG_SPACE(sizeof(int))]{};
	char label[] = "MONITOR 1";
	iovec payload{label, sizeof(label) - 1};
	msghdr msg{};
	msg.msg_iov = &payload;
	msg.msg_iovlen = 1;
	msg.msg_control = control;
	msg.msg_controllen = sizeof(control);
	auto *header = CMSG_FIRSTHDR(&msg);
	header->cmsg_level = SOL_SOCKET;
	header->cmsg_type = SCM_RIGHTS;
	header->cmsg_len = CMSG_LEN(sizeof(int));
	const int fd = reader->get();
	std::memcpy(CMSG_DATA(header), &fd, sizeof(fd));
	return sendmsg(peer, &msg, MSG_NOSIGNAL | MSG_DONTWAIT) == static_cast<ssize_t>(payload.iov_len);
}
}
