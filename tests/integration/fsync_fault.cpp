#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <fcntl.h>
#include <poll.h>
#include <string>
#include <string_view>
#include <sys/socket.h>
#include <sys/timerfd.h>
#include <thread>
#include <unistd.h>

extern "C" int __real_timerfd_create(int clock_id, int flags);

/** @brief 模拟监督定时器成功、第二个路由定时器资源耗尽的启动路径。
 * @param[in] clock_id Linux 时钟编号
 * @param[in] flags 描述符标志
 * @return 正常描述符或置 EMFILE 后返回负一
 */
extern "C" int __wrap_timerfd_create(int clock_id, int flags)
{
	static std::atomic_uint calls{};
	if (std::getenv("NCU_TEST_TIMER") && ++calls == 2) {
		errno = EMFILE;
		return -1;
	}
	return __real_timerfd_create(clock_id, flags);
}

extern "C" int __real_fsync(int fd);

/** @brief 只链接到故障注入程序，指定次序的同步等待测试端释放或模拟介质故障。
 * @param[in] fd 正在同步的文件或目录
 * @return 真实 fsync 结果，注入失败时返回负一并置 EIO
 * @note 最长等待十秒，保证测试失败后能退出。
 */
extern "C" int __wrap_fsync(int fd)
{
	static std::atomic_uint calls{};
	const auto *index = std::getenv("NCU_TEST_SYNC");
	const unsigned selected = !index ? 1U : std::string_view(index) == "2" ? 2U :
		std::string_view(index) == "3" ? 3U : 1U;
	const auto *gate = std::getenv("NCU_TEST_GATE");
	if (gate && ++calls == selected) {
		if (std::string_view(gate) == "fail") {
			errno = EIO;
			return -1;
		}
		if (index) {
			const auto marker = std::string(gate) + ".entered";
			const int signal_fd = open(marker.c_str(), O_CREAT | O_EXCL | O_WRONLY | O_CLOEXEC, 0600);
			if (signal_fd >= 0) {
				close(signal_fd);
			}
		}
		const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
		while (access(gate, F_OK) != 0) {
			if (std::chrono::steady_clock::now() >= deadline) {
				errno = EIO;
				return -1;
			}
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
		}
	}
	return __real_fsync(fd);
}

// 只影响发生采集中断的线程，网关自己的套接字仍可正常创建。
static thread_local unsigned reopen_failures = 0;
extern "C" int __real_socket(int domain, int type, int protocol);

/** @brief 采集线程在故障后连续两次无法分配描述符。
 * @param[in] domain 协议族
 * @param[in] type 类型及标志
 * @param[in] protocol 协议编号
 * @return 真实套接字或注入 EMFILE 后返回负一
 */
extern "C" int __wrap_socket(int domain, int type, int protocol)
{
	if (domain == PF_CAN && reopen_failures) {
		--reopen_failures;
		errno = EMFILE;
		return -1;
	}
	return __real_socket(domain, type, protocol);
}

extern "C" int __real_poll(pollfd *fds, nfds_t count, int timeout);

/** @brief 测试专用，首次采集等待返回硬错误。
 * @param[in,out] fds 描述符集合
 * @param[in] count 元素数
 * @param[in] timeout 轮询超时毫秒
 * @return 就绪元素数或真实调用结果
 */
extern "C" int __wrap_poll(pollfd *fds, nfds_t count, int timeout)
{
	static std::atomic_bool first{true};
	if (count == 1 && timeout == 50 && std::getenv("NCU_TEST_CAPTURE") && first.exchange(false)) {
		reopen_failures = 2;
		fds[0].revents = POLLERR;
		return 1;
	}
	return __real_poll(fds, count, timeout);
}
