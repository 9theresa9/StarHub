#include "Platform/Linux/can/matrices.hpp"
#include "Platform/Linux/can/standalone.hpp"
#include "Platform/Linux/can/text.hpp"
#include "Platform/Linux/os/fd.hpp"
#include "Platform/Linux/storage/files.hpp"
#include "RTE/gateway.hpp"
#include <cerrno>
#include <charconv>
#include <fcntl.h>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <sys/socket.h>
#include <utility>

namespace {
using namespace cp;
using namespace cp::host;

/** @brief 用一对已连接的本地数据报套接字模拟一个经典 CAN 端口。 */
class PairPort final : public FramePort {
	Fd socket_fd;
	bool ingress;
	bool transmit;
	PortCounters stats{};
public:
	/** @brief 接管已验证的描述符，只复制绑定中的方向许可。
	 * @param[in] fd 由启动器传入的非阻塞端点，析构时关闭
	 * @param[in] binding 仅构造期间借用的通道配置
	 */
	PairPort(int fd, const PortBinding &binding)
		: socket_fd(fd), ingress(binding.ingress), transmit(!binding.config.listen)
	{
		check(fcntl(fd, F_SETFD, FD_CLOEXEC));
	}

	/** @brief 借给 epoll 的描述符仅在本端口存活期间有效。 */
	int descriptor() const override
	{
		return socket_fd.get();
	}

	/** @brief 只支持经典帧，不提供内核 CAN 接口索引。 */
	PortCapabilities capabilities() const override
	{
		return {transmit, false};
	}

	/** @brief 返回本实例累计的非法数据报数。 */
	PortCounters counters() const override
	{
		return stats;
	}

	/** @brief 在事件线程消费一个数据报，截断或非法输入整包丢弃。
	 * @return 一个逻辑帧或端口结果，来源最终由 FramePorts 绑定
	 */
	PortRead receive() override
	{
		char text[20]; // 三位 ID、分隔符和最多八字节的十六进制载荷。
		const auto size = recv(descriptor(), text, sizeof(text), MSG_TRUNC);
		if (size < 0) {
			return errno == EAGAIN ? PortResult::empty : port_error(errno);
		}
		if (ingress && static_cast<std::size_t>(size) <= sizeof(text)) {
			const auto frame = parse_frame(0, {text, static_cast<std::size_t>(size)});
			if (frame && frame->format == bsw::Format::classic) {
				return *frame;
			}
		}
		++stats.invalid;
		return PortResult::invalid;
	}

	/** @brief 将已获准的出口副本编码成一条 TX 数据报，拥塞时不重试。
	 * @param[in] frame 由 FramePorts 完成格式和目标校验的帧
	 * @return 完整写入本机套接字才返回 ok，不代表对端已处理
	 */
	PortResult send(const bsw::Frame &frame) override
	{
		const auto packet = render(frame);
		const auto size = ::send(descriptor(), packet.data(), packet.size(), MSG_NOSIGNAL);
		if (size < 0) {
			return port_error(errno);
		}
		return static_cast<std::size_t>(size) == packet.size() ? PortResult::ok : PortResult::io;
	}
};

/** @brief 只接管启动器显式继承的 Unix 数据报端点，拒绝标准流和重复绑定。
 * @param[in] binding 设备名为该进程内的十进制描述符
 * @return 由 FramePorts 独占的驱动，非阻塞标志由公共装配逻辑复核
 * @throws std::invalid_argument 绑定无效时中止启动
 */
std::unique_ptr<FramePort> open_pair(const PortBinding &binding)
{
	const auto &name = binding.device;
	int fd = -1;
	const auto end = name.data() + name.size();
	const auto parsed = std::from_chars(name.data(), end, fd);
	sockaddr_storage peer{};
	socklen_t length = sizeof(peer);
	int type = 0;
	socklen_t type_size = sizeof(type);
	if (parsed.ec != std::errc{} || parsed.ptr != end || fd < 3 || fcntl(fd, F_GETFD) != 0 ||
	    getpeername(fd, reinterpret_cast<sockaddr *>(&peer), &length) != 0 || peer.ss_family != AF_UNIX ||
	    getsockopt(fd, SOL_SOCKET, SO_TYPE, &type, &type_size) != 0 || type != SOCK_DGRAM) {
		throw std::invalid_argument("expected an inherited Unix datagram endpoint");
	}
	return std::make_unique<PairPort>(fd, binding);
}
}

/** @brief 读取合成车型与白名单，将驱动交给现有最小网关事件循环。
 * @param[in] argc 包含程序名在内的参数个数
 * @param[in] argv 依次传入 DBC 和已填入描述符的路由文件路径
 * @return 正常停机为零，装配或运行失败为一
 */
int main(int argc, char **argv)
{
	try {
		if (argc != 3) {
			throw std::invalid_argument("usage: pair_gateway vehicle.dbc policy.routes");
		}
		auto matrices = cp::host::load_matrices({{0, argv[1]}});
		cp::GatewayPath gateway;
		gateway.configure(cp::bsw::RouteTable(cp::host::load_file(argv[2], 65536), matrices.catalog));
		for (const char bus : cp::bsw::bus_names) {
			if (gateway.routes().contains(bus) && gateway.routes().channel(bus).driver != "pair") {
				throw std::invalid_argument("only pair ports are allowed in this example");
			}
		}
		gateway.load_signals(std::move(matrices.signals.at(0)));
		gateway.validate_signals();
		const cp::host::FrameDriver drivers[] = {{"pair", open_pair}};
		return cp::host::serve_gateway(gateway, drivers);
	} catch (const std::exception &error) {
		std::cerr << error.what() << '\n';
		return 1;
	}
}
