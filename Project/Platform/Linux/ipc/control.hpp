#pragma once
#include "Platform/Linux/ipc/replies.hpp"
#include "Platform/Linux/ipc/monitor.hpp"
#include "Platform/Linux/os/fd.hpp"
#include "Platform/Linux/os/maintenance.hpp"
#include <functional>
#include <string_view>

namespace cp { class Runtime; }
namespace cp::host {
class FaultLog;
class EthernetServer;
class SessionClient;
class Supervisor;

/** @brief 本机控制连接的生命周期以及慢命令、持久化回复的背压。 */
class Control {
	int ep;
	Runtime &rt;
	EthernetServer &ethernet;
	SessionClient *communication;
	const Supervisor &supervisor;
	FaultLog *audit_log;
	Maintenance maintenance;
	ReloadStatus last_reload = ReloadStatus::idle;
	Replies replies;
	std::optional<Monitor> page;
	std::optional<Fd> listener, peer;
	bool bench_sender = false;
	bool waiting = false, abandoned = false;
	std::function<std::string()> metrics;
	void disconnect();
	std::optional<bool> execute(std::string_view input);
public:
	Control(int poller, const Settings &settings, Runtime &runtime, EthernetServer &server,
		SessionClient *client, const Supervisor &monitor, FaultLog *journal, std::function<std::string()> counters);
	~Control();
	std::optional<bool> receive(int fd);
	std::optional<bool> complete();
	void flush(std::optional<bool> reply, std::uint64_t ticket, std::uint64_t durable);
};
}
