#include "Platform/Linux/ipc/control.hpp"
#include "Platform/Linux/ipc/controller.hpp"
#include "Platform/Linux/bench/commands.hpp"
#include "Platform/Linux/ethernet/server.hpp"
#include "Platform/Linux/os/supervision.hpp"
#include "Platform/Linux/os/settings.hpp"
#include "Platform/Linux/communication/client.hpp"
#include "Platform/Linux/os/fault_log.hpp"
#include "RTE/runtime.hpp"
#include <array>
#include <cerrno>
#include <stdexcept>
#include <sys/epoll.h>
#include <sys/socket.h>

namespace cp::host {
/** @brief 绑定本机控制端和台架发送端口，实车接口不通过此路径发送。
 * @param[in] poller 事件集合
 * @param[in] settings 只读平台配置
 * @param[in,out] runtime 单写者运行时
 * @param[in,out] server 以太网服务
 * @param[in,out] client 可选的统一通信适配器
 * @param[in] monitor 周期监控器
 * @param[in,out] journal 可选的异步审计端口
 * @param[in] counters 网关测量读取端口
 */
Control::Control(int poller, const Settings &settings, Runtime &runtime, EthernetServer &server,
		 SessionClient *client, const Supervisor &monitor, FaultLog *journal, std::function<std::string()> counters)
	: ep(poller), rt(runtime), ethernet(server), communication(client), supervisor(monitor),
	  audit_log(journal), maintenance(settings), metrics(std::move(counters))
{
	if (settings.backend != Backend::service) {
		rt.defer_images([this] { return maintenance.start(Task::image); });
		return;
	}
	if (settings.monitor_enabled) {
		page.emplace();
		page->publish(rt.time_ms(), rt.gateway_counts());
	}
	listener.emplace(socket(AF_UNIX, SOCK_SEQPACKET | SOCK_NONBLOCK | SOCK_CLOEXEC, 0));
	bind_local(listener->get(), settings.socket_name);
	watch(ep, listener->get());
	if (!settings.with_bus) {
		bench_sender = true;
		rt.set_transmitter([this](const bsw::Frame &frame) {
			const bool sent = peer && send_packet(peer->get(), render(frame));
			if (sent) {
				rt.record(frame, true);
			}
			return sent;
		});
	}
	rt.defer_images([this] { return maintenance.start(Task::image); });
}

/** @brief 工作线程关闭前解除镜像任务和控制端发送绑定。 */
Control::~Control()
{
	rt.defer_images({});
	if (bench_sender) {
		rt.set_transmitter({});
	}
}

/** @brief 清理连接私有响应和诊断状态，保留实际传输会话。 */
void Control::disconnect()
{
	if (waiting) {
		abandoned = true;
	}
	replies.reset();
	rt.reset_controller();
	peer.reset();
	if (!communication) {
		rt.link(false);
	}
}

/** @brief 派发平台命令，业务命令仍进入统一台架解析器。
 * @param[in] input 完整的本机控制数据包
 * @return 已完成的接受状态，空值表示等待后台任务
 */
std::optional<bool> Control::execute(std::string_view input)
{
	if (waiting || input.empty()) {
		return false;
	}
	if (input == "MONITOR") {
		return page && peer && page->share(peer->get());
	}
	if (input == "METRICS" || input == "OBSERVE") {
		if (input == "OBSERVE" && !rt.query(input)) {
			return false;
		}
		static constexpr std::array labels{"IDLE", "APPLIED", "UNAVAILABLE", "INVALID",
			"INCOMPATIBLE", "IO", "BUSY", "EXHAUSTED"};
		rt.emit(metrics() + " route_reload=" + labels.at(static_cast<std::size_t>(last_reload)) + replies.status());
	} else if (input == "SCHED") {
		rt.emit(supervisor.status());
	} else if (input == "ETH") {
		rt.emit(ethernet.status());
	} else if (input == "KEY RELOAD" || input == "RESOURCES" || input == "CONFIG RELOAD") {
		const auto task = input == "KEY RELOAD" ? Task::key :
			input == "CONFIG RELOAD" ? Task::routes : Task::resources;
		if (!maintenance.start(task)) {
			if (task == Task::routes) {
				last_reload = ReloadStatus::busy;
			}
			if (audit_log && task != Task::resources) {
				audit_log->audit(rt.time_ms(), task == Task::key ? AuditAction::key : AuditAction::routes, false);
			}
			return false;
		}
		return {};
	} else if (input == "CERT") {
		rt.emit(communication ? communication->certificate_status() : "CERT state=DISABLED");
	} else if (input == "CERT RELOAD") {
		const bool accepted = communication && communication->reload();
		if (audit_log) {
			audit_log->audit(rt.time_ms(), AuditAction::certificate_request, accepted);
		}
		return accepted;
	} else if (input == "COMM") {
		const auto state = communication ? communication->status() : "transport=disabled";
		rt.emit("COMM " + state);
	} else {
		const bool accepted = command(rt, input, true).has_value();
		if (accepted && rt.awaiting_image()) {
			return {};
		}
		return accepted;
	}
	return true;
}

/** @brief 每轮最多接入一个连接或消费一个完整数据包。
 * @param[in] fd 就绪描述符
 * @return 需要向当前连接发送的命令结论，无命令或后台任务在途时为空
 */
std::optional<bool> Control::receive(int fd)
{
	if (listener && fd == listener->get()) {
		if (accept_controller(fd, peer)) {
			watch(ep, peer->get());
		}
		return {};
	}
	if (!peer || fd != peer->get()) {
		return {};
	}
	char buffer[160];
	const auto n = recv(fd, buffer, sizeof(buffer), MSG_TRUNC);
	if (n < 0 && (errno == EAGAIN || errno == EINTR)) {
		return {};
	}
	if (n <= 0) {
		disconnect();
		return {};
	}
	if (n >= 160) {
		return false;
	}
	auto reply = execute(std::string_view(buffer, static_cast<std::size_t>(n)));
	if (!reply.has_value()) {
		waiting = true;
		check(epoll_ctl(ep, EPOLL_CTL_DEL, fd, nullptr));
	}
	return reply;
}

/** @brief 回到事件线程后再应用后台结果，不向下一连接交付旧响应。
 * @return 仅本机请求完成时返回其结果
 */
std::optional<bool> Control::complete()
{
	if (page) {
		page->publish(rt.time_ms(), rt.gateway_counts());
	}
	const auto result = maintenance.take();
	if (!result) {
		return {};
	}
	std::optional<bool> local;
	if (result->task == Task::image) {
		local = rt.image_result(result->verified);
	} else if (result->task == Task::routes) {
		if (result->uncertain || (result->routes && !rt.reload_routes(std::move(*result->routes)))) {
			throw std::runtime_error("route publication uncertain");
		}
		// 落盘已完成的配置即使客户端断开也必须生效。
		last_reload = result->reload;
		local = bool(result->routes);
		if (result->routes) {
			maintenance.retire(std::move(result->routes));
		}
	} else if (result->task == Task::key) {
		local = !abandoned && peer && ethernet.install(std::move(result->key));
	} else {
		if (!abandoned) {
			rt.emit(std::move(result->resources));
		}
		local = true;
	}
	if (!local.has_value()) {
		return {};
	}
	if (audit_log && (result->task == Task::key || result->task == Task::routes)) {
		const auto action = result->task == Task::key ? AuditAction::key : AuditAction::routes;
		audit_log->audit(rt.time_ms(), action, *local);
	}
	waiting = false;
	if (std::exchange(abandoned, false) || !peer) {
		return {};
	}
	watch(ep, peer->get());
	return local;
}

/** @brief 按提交代号发送本周期应答与异步事件。
 * @param[in] reply 本次控制命令的结论
 * @param[in] ticket 当前周期所需提交代号
 * @param[in] durable 已完成代号
 */
void Control::flush(std::optional<bool> reply, std::uint64_t ticket, std::uint64_t durable)
{
	if (reply.has_value()) {
		rt.emit(*reply ? "OK" : "REJECTED");
	}
	auto messages = rt.drain();
	if (peer && !replies.cycle(ep, peer->get(), std::move(messages), reply.has_value(), ticket, durable)) {
		disconnect();
	}
}
}
