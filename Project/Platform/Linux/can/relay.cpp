#include "Platform/Linux/can/relay.hpp"
#include <cerrno>
#include <linux/can.h>
#include <linux/can/isotp.h>
#include <netinet/in.h>
#include <stdexcept>
#include <sys/socket.h>

namespace cp::host {
/** @brief 复用已经通过虚拟设备检查的通道，仅在本机监听。
 * @param[in] poller 所属事件集合
 * @param[in] device 已校验的接口编号
 * @param[in] link 本端点的主诊断映射
 * @param[in] links 已校验的全部映射
 */
Relay::Relay(int poller, int device, const bsw::DiagnosticLink &link, std::span<const bsw::DiagnosticLink> links)
	: ep(poller), config(link), index(device),
	  listener(socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0)), protocol(config.address, config.tester)
{
	if (index <= 0) {
		throw std::runtime_error("missing diagnostic interface");
	}
	for (const auto &candidate : links) {
		if (candidate.additional && candidate.port == link.port && candidate.bus == link.bus) {
			targets.push_back(candidate);
		}
	}
	sockaddr_in addr{};
	addr.sin_family = AF_INET;
	addr.sin_port = htons(static_cast<std::uint16_t>(config.port));
	addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	check(bind(listener.get(), reinterpret_cast<sockaddr *>(&addr), sizeof(addr)));
	check(listen(listener.get(), 1));
	watch(ep, listener.get());
}

/** @brief 接口被替换时丢弃旧连接及在途数据。
 * @param[in] device 新的内核接口编号
 */
void Relay::rebind(int device)
{
	close_session();
	index = device;
}

/** @brief 关闭会话及请求私有的传输端，防止遗留接收队列跨连接复用。 */
void Relay::close_session()
{
	transport.reset();
	client.reset();
	protocol = bsw::DiagnosticRelay(config.address, config.tester);
	used = size = sent = 0;
}

/** @brief 使用单调时间限制请求和空闲连接寿命。
 * @param[in] now 单调毫秒
 * @param[in] permitted 电源和总线许可
 */
void Relay::tick(Millis now, bool permitted)
{
	if (client && (!permitted || now - since >= (transport ? 2000U : 10000U))) {
		timeouts += permitted ? 1U : 0U;
		close_session();
	}
}

/** @brief 通过内核 ISO-TP 发起一次只读请求。
 * @param[in] pdu 已验证请求
 * @return 成功提交时为真
 */
bool Relay::submit(bsw::View pdu)
{
	const int fd = socket(AF_CAN, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, CAN_ISOTP);
	if (fd < 0) {
		return false;
	}
	transport.emplace(fd);
	sockaddr_can addr{};
	addr.can_family = AF_CAN;
	addr.can_ifindex = index;
	const bsw::DiagnosticLink *mapping = &config;
	for (const auto &candidate : targets) {
		if (candidate.address == protocol.target()) {
			mapping = &candidate;
			break;
		}
	}
	if (mapping->address != protocol.target()) {
		transport.reset();
		return false;
	}
	addr.can_addr.tp.tx_id = mapping->request;
	addr.can_addr.tp.rx_id = mapping->response;
	if (bind(fd, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) ||
	    send(fd, pdu.data(), pdu.size(), MSG_NOSIGNAL) != static_cast<ssize_t>(pdu.size())) {
		transport.reset();
		return false;
	}
	watch(ep, fd);
	return true;
}

/** @brief 按头部声明精确分次读取，不吞掉下一条 TCP 消息。
 * @param[in] now 单调毫秒
 * @param[in] permitted 当前是否允许诊断
 * @return 可继续保持连接时为真
 */
bool Relay::receive(Millis now, bool permitted)
{
	if (!permitted || transport) {
		return false;
	}
	const auto expected = used < 8 ? 8U : 8U + bsw::read_be(bsw::View(input).subspan(4, 4));
	const auto n = recv(client->get(), input.data() + used, expected - used, 0);
	if (n <= 0) {
		return n < 0 && (errno == EINTR || errno == EAGAIN);
	}
	used += static_cast<std::size_t>(n);
	if (used < 8) {
		return true;
	}
	const auto length = bsw::read_be(bsw::View(input).subspan(4, 4));
	if (length > input.size() - 8) {
		return false;
	}
	if (used < length + 8) {
		return true;
	}
	bsw::Writer out(output);
	const auto pdu = protocol.request(out, bsw::View(input).first(used), targets);
	if (!pdu.empty()) {
		protocol.acknowledge(out, submit(pdu));
	}
	since = now;
	used = 0;
	size = out.data().size();
	return size && flush();
}

/** @brief 接收一次重组结果，保留尚未发完的确认应答。
 * @return 数据与请求一致且连接可用时为真
 */
bool Relay::respond()
{
	std::array<std::uint8_t, 512> pdu{};
	const auto n = recv(transport->get(), pdu.data(), pdu.size(), MSG_TRUNC);
	if (n < 0 && (errno == EAGAIN || errno == EINTR)) {
		return true;
	}
	if (size > output.size() - 524) {
		return false;
	}
	bsw::Writer out{bsw::Buffer(output).subspan(size)};
	if (n <= 0 || static_cast<std::size_t>(n) > pdu.size() ||
	    !protocol.response(out, bsw::View(pdu).first(static_cast<std::size_t>(n)))) {
		return false;
	}
	if (pdu[0] != 0x7f || pdu[2] != 0x78) {
		transport.reset();
	} else if (size) {
		return false;
	}
	size += out.data().size();
	return flush();
}

/** @brief 短写时改为等待可写，每轮只尝试一次。
 * @return 发送成功或仍可等待时为真
 */
bool Relay::flush()
{
	const auto n = send(client->get(), output.data() + sent, size - sent, MSG_NOSIGNAL);
	if (n > 0) {
		sent += static_cast<std::size_t>(n);
	} else if (!n || (errno != EAGAIN && errno != EINTR)) {
		return false;
	}
	if (sent == size) {
		sent = size = 0;
	}
	watch(ep, client->get(), true, size != 0);
	return true;
}

/** @brief 每轮处理一次接入、读写或响应事件。
 * @param[in] fd 就绪描述符
 * @param[in] now 单调毫秒
 * @param[in] permitted 运行许可
 * @return 是否属于本端点
 */
bool Relay::handle(int fd, Millis now, bool permitted)
{
	if (fd == listener.get()) {
		const int accepted = accept4(fd, nullptr, nullptr, SOCK_NONBLOCK | SOCK_CLOEXEC);
		if (accepted < 0 && errno != EINTR && errno != EAGAIN && errno != ECONNABORTED) {
			check(accepted);
		}
		if (accepted >= 0) {
			if (client || !permitted) {
				Fd discard(accepted);
				++rejected;
			} else {
				client.emplace(accepted);
				since = now;
				watch(ep, accepted);
			}
		}
		return true;
	}
	bool ok = false;
	if (transport && transport->get() == fd) {
		ok = respond();
	} else if (client && client->get() == fd) {
		ok = size ? flush() : receive(now, permitted);
	} else {
		return false;
	}
	if (!ok) {
		++rejected;
		close_session();
	}
	return true;
}

/** @brief 查询会话异常。
 * @return 超时与拒绝计数
 */
std::string Relay::metrics() const
{
	const auto suffix = "_" + std::to_string(config.port) + "=";
	return " diag_timeouts" + suffix + std::to_string(timeouts) + " diag_rejected" + suffix + std::to_string(rejected);
}
}
