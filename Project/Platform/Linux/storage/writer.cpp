#include "Platform/Linux/storage/writer.hpp"
#include "Platform/Linux/os/thread.hpp"
#include "Config/schedule.hpp"
#include <algorithm>
#include <cerrno>
#include <stdexcept>
#include <sys/eventfd.h>

namespace cp::host {
/** @brief 持久化关闭时不创建工作线程和完成描述符。
 * @param[in] ep 主循环的 epoll 实例
 * @param[in,out] port 寿命覆盖写线程的存储端口
 */
CheckpointWriter::CheckpointWriter(int ep, bsw::CheckpointPort &port) : storage(port)
{
	if (storage.enabled()) {
		notification.emplace(eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC));
		watch(ep, notification->get());
		worker = std::jthread([this] { run(); });
	}
}

/** @brief 异常退出时只排空已移交的快照，禁止覆盖可能存在的 pending 文件。 */
CheckpointWriter::~CheckpointWriter()
{
	work.close();
}

/** @brief 加密、写盘、同步和替换均在单个工作线程执行。
 * @note 不访问 Runtime 或可变 NvM。失败后停止，保留恢复现场。
 */
void CheckpointWriter::run()
{
	name_thread("sh-checkpoint");
	while (const auto snapshot = work.pop()) {
		try {
			storage.persist(*snapshot);
		} catch (...) {
			failure = std::current_exception();
		}
		completed.store(true, std::memory_order_release);
		completed.notify_one();
		while (eventfd_write(notification->get(), 1) != 0 && errno == EINTR) {
			// 通知只用于唤醒，周期事件也会检查完成标志。
		}
		if (failure) {
			return;
		}
	}
}

/** @brief 消费完成通知，只有成功发布才推进持久化代号。
 * @throws std::exception 原样传播后端错误，不重试覆盖恢复点
 */
void CheckpointWriter::complete()
{
	eventfd_t count;
	while (eventfd_read(notification->get(), &count) != 0 && errno == EINTR) {
		// 信号中断不代表新一代提交完成。
	}
	if (completed.exchange(false, std::memory_order_acquire)) {
		if (failure) {
			std::rethrow_exception(failure);
		}
		const auto elapsed = std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - started);
		peak_us = std::max<std::int64_t>(peak_us, elapsed.count());
		durable = issued;
		stalled = false;
	}
}

/** @brief 非阻塞推进提交，繁忙时只保留 NvM 脏标志。
 * @param[in] ready 就绪描述符，负一表示手动推进
 * @return 本轮回复和通信请求至少需要等待的代号
 * @note 超时停止喂狗。未完成的磁盘操作不取消，也不并行重试。
 */
std::uint64_t CheckpointWriter::submit(int ready)
{
	if (!notification) {
		return 0;
	}
	// 标志可能早于 eventfd 写入可见。迟到的唤醒仍须消费，无关帧省去一次系统调用。
	if (ready == notification->get() || completed.load(std::memory_order_acquire)) {
		complete();
	}
	const auto now = Clock::now();
	if (durable != issued) {
		if (!stalled && now - started >= config::storage_timeout) {
			stalled = true;
			++timeouts;
		}
		if (storage.dirty()) {
			peak = 2;
			return issued + 1;
		}
	} else if (storage.dirty()) {
		if (!work.push(storage.capture())) {
			throw std::logic_error("checkpoint queue invariant");
		}
		started = now;
		++issued;
		peak = std::max(peak, 1U);
	}
	return issued;
}

/** @brief 报告在途及待合并状态。
 * @return 供 METRICS 使用的累计计数
 */
std::string CheckpointWriter::status() const
{
	return " durable=" + std::to_string(durable) + " storage_peak=" + std::to_string(peak) +
		" storage_timeouts=" + std::to_string(timeouts) + " storage_busy=" + std::to_string(issued != durable) +
		" storage_ack_peak_us=" + std::to_string(peak_us);
}

/** @brief 停止接收后等待在途结果，再把最后的脏快照转交同一工作线程。
 * @throws std::exception 任意提交失败时退出失败
 */
void CheckpointWriter::finish()
{
	if (!notification) {
		return;
	}
	if (issued != durable) {
		completed.wait(false, std::memory_order_acquire);
		complete();
	}
	submit();
	work.close();
	worker.join();
	complete();
}
}
