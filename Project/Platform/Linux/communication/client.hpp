#pragma once
#include "Platform/Linux/cloud/identity.hpp"
#include "Platform/Linux/communication/transport.hpp"
#include "Platform/Linux/os/bounded_queue.hpp"
#include "RTE/session_port.hpp"
#include <atomic>
#include <memory>
#include <thread>

namespace cp::host {
/** @brief 通信线程只处理请求和只读凭据快照。登录、换证与 ACK 由事件循环提交。 */
class SessionClient {
	using Credentials = std::shared_ptr<const Identity>;
	enum class Action { send, disconnect, reload };
	struct Job {
		Action action;
		std::uint64_t epoch;
		Credentials identity{};
		std::optional<SessionRequest> request{};
	};
	struct Completion {
		std::uint64_t epoch;
		MessageKind kind;
		std::uint64_t sequence;
		Outcome outcome;
		std::string command{};
	};
	const CommunicationConfig &cfg;
	std::unique_ptr<Transport> local;
	BoundedQueue<Job, 4> jobs;
	BoundedQueue<Completion, 4> results;
	BoundedQueue<Credentials, 1> loaded;
	Credentials active, candidate;
	std::atomic<std::uint64_t> epoch{0}, lost_results{0};
	std::uint64_t seen_losses = 0, failures = 0, rejected = 0, confirmed = 0;
	std::uint64_t generation = 1, reload_failures = 0;
	std::string_view reload_state = "idle";
	Millis next_login = 0, backoff = 1000, next_check;
	std::optional<Millis> poll_sent;
	std::optional<SessionRequest> deferred; ///< 只保留当前会话的一个待提交请求
	std::uint64_t required = 0;
	Millis next_poll = 0;
	bool asleep = false, blocked = false;
	std::jthread worker;
	void run();
	void reset();
	void offline(SessionPort &rt);
	void update_identity(SessionPort &rt);
	void rollback();
public:
	explicit SessionClient(const CommunicationConfig &config);
	~SessionClient();
	void update(SessionPort &rt);
	void flush(SessionPort &rt, std::uint64_t ticket, std::uint64_t durable);
	bool reload();
	std::string certificate_status() const;
	bool retrying(Millis now) const { return blocked || now < next_login; }
	std::uint64_t failure_count() const { return failures; }
	std::string status() const;
};
}
