#pragma once
#include "BSW/Storage/checkpoint_port.hpp"
#include "Platform/Linux/os/bounded_queue.hpp"
#include "Platform/Linux/os/fd.hpp"
#include <atomic>
#include <exception>
#include <thread>

namespace cp::host {
/** @brief 一个在途快照与一个待合并的脏状态，代号只在事件线程推进。 */
class CheckpointWriter {
	using Clock = std::chrono::steady_clock;
	bsw::CheckpointPort &storage;
	std::optional<Fd> notification;
	BoundedQueue<std::string, 1> work;
	std::exception_ptr failure;
	std::atomic<bool> completed{false}; ///< 以释放和获取语义传递异常
	std::uint64_t issued = 0, durable = 0, timeouts = 0;
	unsigned peak = 0;
	bool stalled = false;
	Clock::time_point started{};
	std::int64_t peak_us = 0;
	std::jthread worker;
	void run();
	void complete();
public:
	CheckpointWriter(int ep, bsw::CheckpointPort &port);
	~CheckpointWriter();
	std::uint64_t submit(int ready = -1);
	std::uint64_t committed() const { return durable; }
	bool healthy() const { return !stalled; }
	std::string status() const;
	void finish();
};
}
