#pragma once
#include "Platform/Linux/os/bounded_queue.hpp"
#include "BSW/Security/csm.hpp"
#include "BSW/Communication/pdur.hpp"
#include <atomic>
#include <memory>
#include <thread>
#include <variant>

namespace cp::host {
struct Settings;
enum class ReloadStatus { idle, applied, unavailable, invalid, incompatible, io, busy, exhausted };
enum class Task { image, key, routes, resources };
struct MaintenanceResult {
	Task task;
	bool verified = false;
	std::unique_ptr<bsw::Key> key;
	std::string resources;
	std::unique_ptr<bsw::PduR::Prepared> routes;
	ReloadStatus reload = ReloadStatus::unavailable;
	bool uncertain = false;
};

/** @brief 本机控制端与远程验签各至多一项，工作线程不持有 Runtime。 */
class Maintenance {
	const Settings &settings;
	using Retired = std::unique_ptr<bsw::PduR::Prepared>;
	BoundedQueue<std::variant<Task, Retired>, 3> requests; ///< 一个本地任务、一次远程验签、一个退役计划
	BoundedQueue<std::unique_ptr<MaintenanceResult>, 2> results;
	std::atomic<bool> overflow{false};
	std::jthread worker;
	void run();
public:
	explicit Maintenance(const Settings &config);
	~Maintenance();
	bool start(Task task) { return requests.push(task); }
	void retire(Retired plan);
	std::unique_ptr<MaintenanceResult> take();
};
}
