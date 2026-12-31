#include "Platform/Linux/recorder/recorder.hpp"
#include "RTE/runtime.hpp"
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <system_error>
#include <cerrno>
#include <cstring>
#include <linux/can/raw.h>
#include <poll.h>
#include <sstream>
#include <sys/socket.h>

namespace cp::host {
/** @brief 在启动期绑定台架采集和事件标记端口。
 * @param[in,out] rt 单写者运行时
 * @param[in] settings 记录目录与采集参数
 * @return 独占记录仪，禁用时返回空指针
 */
std::unique_ptr<Recorder> Recorder::attach(Runtime &rt, const Settings &settings)
{
	if (!settings.recorder) {
		return {};
	}
	auto instance = std::make_unique<Recorder>(*settings.recorder, settings.backend != Backend::replay);
	std::function<bool(Trigger, Millis)> trigger;
	if (settings.recorder->event_frames) {
		trigger = [p = instance.get()](Trigger reason, Millis at) { return p->mark(reason, at); };
	}
	rt.connect_recorder([p = instance.get()](const bsw::Frame &frame, Millis time, bool tx) {
		p->bench(frame, time, tx);
	}, std::move(trigger), [p = instance.get()] { return p->status(); });
	return instance;
}

/** @brief 在采集序列中插入事件标记。
 * @param[in] reason 触发来源
 * @param[in] time 回放毫秒
 * @return 已受理时返回真
 */
bool Recorder::mark(Trigger reason, Millis time)
{
	if (!live) {
		return incident.trigger(reason, time);
	}
	Entry entry{};
	entry.trigger = reason;
	entry.at = Incident::now();
	if (!queue.push(entry)) {
		++incident.errors;
		return false;
	}
	return true;
}

/** @brief 非阻塞投递原始记录，队满时累计丢帧。
 * @param[in,out] entry 待入队记录，启用事件捕获时补充单调时间
 */
void Recorder::submit(Entry &entry)
{
	if (cfg.event_frames) {
		entry.at = Incident::now();
	}
	++captured;
	if (!queue.push(entry)) {
		++dropped;
	}
}

/** @brief 将合成帧转换为内部记录，保留台架时间与收发方向。
 * @param[in] frame 已通过语法检查的台架帧
 * @param[in] ms 虚拟时钟毫秒
 * @param[in] tx 是否为出口副本
 */
void Recorder::bench(const bsw::Frame &frame, Millis ms, bool tx)
{
	Entry entry{};
	entry.ns = ms;
	entry.at = ms;
	entry.channel = frame.bus;
	entry.tx = tx;
	entry.fd = frame.format != bsw::Format::classic;
	entry.frame.flags = frame.format == bsw::Format::brs ? CANFD_BRS : 0;
	entry.frame.can_id = frame.id;
	entry.frame.len = static_cast<std::uint8_t>(frame.length);
	std::memcpy(entry.frame.data, frame.data.data(), frame.length);
	if (live) {
		submit(entry);
	} else {
		// 离线回放不受总线时序约束，写满磁盘应明确失败，不允许静默丢帧。
		++captured;
		if (!append(entry)) {
			throw std::runtime_error("CAN replay recording failed");
		}
	}
}

/** @brief 仅由采集线程关闭故障套接字，每次中断只累计一个缺口。 */
void Recorder::disconnect_input()
{
	capture_online = false;
	input.reset();
	++errors;
	++gaps;
}

/** @brief 专用 RAW 套接字不发送、不复用网关过滤器。保留 EFF、RTR、ERR 与 FD 标志。 */
bool Recorder::receive()
{
	Entry entry{};
	sockaddr_can source{};
	alignas(cmsghdr) char ancillary[CMSG_SPACE(sizeof(timespec)) + CMSG_SPACE(sizeof(std::uint32_t))]{};
	iovec data{&entry.frame, sizeof(entry.frame)};
	msghdr message{};
	message.msg_name = &source;
	message.msg_namelen = sizeof(source);
	message.msg_iov = &data;
	message.msg_iovlen = 1;
	message.msg_control = ancillary;
	message.msg_controllen = sizeof(ancillary);
	const auto n = recvmsg(input->get(), &message, MSG_DONTWAIT);
	if (n < 0) {
		if (errno != EAGAIN && errno != EINTR) {
			disconnect_input();
		}
		return false;
	}
	if ((n != CAN_MTU && n != CANFD_MTU) || (message.msg_flags & (MSG_TRUNC | MSG_CTRUNC)) ||
	    entry.frame.len > (n == CAN_MTU ? CAN_MAX_DLEN : CANFD_MAX_DLEN)) {
		++errors;
		return true;
	}
	entry.index = source.can_ifindex;
	entry.fd = n == CANFD_MTU;
	entry.tx = (message.msg_flags & MSG_DONTROUTE) != 0;
	for (auto *c = CMSG_FIRSTHDR(&message); c; c = CMSG_NXTHDR(&message, c)) {
		if (c->cmsg_level != SOL_SOCKET) {
			continue;
		}
		if (c->cmsg_type == SCM_TIMESTAMPNS && c->cmsg_len >= CMSG_LEN(sizeof(timespec))) {
			timespec stamp{};
			std::memcpy(&stamp, CMSG_DATA(c), sizeof(stamp));
			entry.ns = static_cast<std::uint64_t>(stamp.tv_sec) * 1000000000ULL +
				static_cast<std::uint64_t>(stamp.tv_nsec);
		} else if (c->cmsg_type == SO_RXQ_OVFL && c->cmsg_len >= CMSG_LEN(sizeof(overflow))) {
			std::uint32_t value;
			std::memcpy(&value, CMSG_DATA(c), sizeof(value));
			kernel_lost += value - overflow;
			overflow = value;
		}
	}
	submit(entry);
	return true;
}

/** @brief 在独立线程轮询总线，收到停止请求后有界排空。
 * @param[in] stop 采集线程停止令牌
 */
void Recorder::capture(std::stop_token stop)
{
	using namespace std::chrono_literals;
	std::mutex mutex;
	std::condition_variable_any wake;
	auto delay = 100ms;
	while (!stop.stop_requested()) {
		if (!input) {
			std::unique_lock lock(mutex);
			wake.wait_for(lock, stop, delay, [] { return false; });
			if (stop.stop_requested()) {
				break;
			}
			delay = std::min(delay * 2, 5000ms);
			try {
				open_input();
				++reopens;
			} catch (const std::system_error &) {
				input.reset();
				++open_errors;
				continue;
			}
		}
		pollfd descriptor{input->get(), POLLIN, 0};
		const auto count = poll(&descriptor, 1, 50);
		if (count < 0 && errno == EINTR) {
			continue;
		}
		if (count < 0 || (descriptor.revents & (POLLHUP | POLLNVAL | POLLERR))) {
			disconnect_input();
			continue;
		}
		if (count > 0) {
			for (unsigned i = 0; i < 256 && receive(); ++i) {
			}
		}
		if (input) {
			delay = 100ms;
		}
	}
	capture_online = false;
	if (!input) {
		return;
	}
	// 总线可能持续有流量，退出时有界排空，不能无限阻塞关机。
	for (unsigned i = 0; i < 8192; ++i) {
		if (!receive()) {
			return;
		}
	}
	++errors;
}

/** @brief 汇总独立记录队列、内核和写盘计数。
 * @return RECORDER 状态行，计数跨文件轮转累计
 */
std::string Recorder::status() const
{
	std::ostringstream out;
	out << "RECORDER captured=" << captured.load() << " written=" << written.load()
	    << " queue_lost=" << dropped.load() << " kernel_lost=" << kernel_lost.load()
	    << " errors=" << errors.load() << " rotations=" << rotations.load();
	if (cfg.event_frames) {
		out << " triggers=" << incident.triggers.load() << " clips=" << incident.clips.load()
		    << " pre_evicted=" << incident.evicted.load() << " event_errors=" << incident.errors.load();
	}
	out << " queue_peak=" << queue.peak() << " capture_online=" << capture_online.load()
	    << " gaps=" << gaps.load() << " reopens=" << reopens.load() << " open_errors=" << open_errors.load()
	    << " write_failed=" << write_failed.load();
	return out.str();
}

/** @brief 停止采集，等待写入队列排空后关闭事件片段。
 * @param[in] time 回放结束时的虚拟毫秒
 */
void Recorder::finish(Millis time)
{
	if (finished) {
		return;
	}
	finished = true;
	const auto stopped = live ? Incident::now() : time;
	if (reader.joinable()) {
		reader.request_stop();
		reader.join();
	}
	queue.close();
	if (writer.joinable()) {
		writer.join();
	} else if (file && fdatasync(file->get())) {
		write_failed = true;
		++errors;
	}
	incident.finish(stopped);
}

/** @brief 正常与异常退出共用幂等的停止流程。 */
Recorder::~Recorder()
{
	finish();
}
}
