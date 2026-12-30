#pragma once
#include "Platform/Linux/cloud/transport.hpp"
#include "Platform/Linux/os/bounded_queue.hpp"
#include "RTE/runtime.hpp"
#include <atomic>
#include <thread>

namespace cp::host {
/** @brief 云线程仅接触请求副本。登录、ACK 和故障状态只允许事件循环线程更新。 */
class CloudClient {
	struct Job {
		std::uint64_t epoch;
		std::optional<CloudRequest> request;
	};
	struct Completion {
		std::uint64_t epoch;
		CloudKind kind;
		std::uint64_t sequence;
		Outcome outcome;
	};
	const CloudConfig &cfg;
	BoundedQueue<Job, 4> jobs;
	BoundedQueue<Completion, 4> results;
	std::atomic<std::uint64_t> epoch{0};
	std::uint64_t failures = 0, rejected = 0, confirmed = 0;
	Millis next_login = 0, backoff = 1000;
	bool asleep = false;
	std::jthread worker;
	void run();
	void reset();
	void offline(Runtime &rt);
public:
	explicit CloudClient(const CloudConfig &config);
	~CloudClient();
	void update(Runtime &rt);
	void flush(Runtime &rt);
	std::string status() const;
};
}
