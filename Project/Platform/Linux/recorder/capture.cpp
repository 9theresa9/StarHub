#include "Platform/Linux/recorder/recorder.hpp"
#include "RTE/runtime.hpp"
#include <cerrno>
#include <cstring>
#include <linux/can/raw.h>
#include <poll.h>
#include <sstream>
#include <sys/socket.h>

namespace cp::host {
std::unique_ptr<Recorder> Recorder::attach(Runtime &rt, const Settings &settings)
{
	if (!settings.recorder) {
		return {};
	}
	auto instance = std::make_unique<Recorder>(*settings.recorder, settings.backend != Backend::replay);
	if (settings.recorder->event_frames) {
		rt.record_trigger = [p = instance.get()](Trigger reason, Millis at) { return p->mark(reason, at); };
	}
	rt.record_status = [p = instance.get()] { return p->status(); };
	rt.record_bench = [p = instance.get()](const bsw::Frame &frame, Millis time, bool tx) {
		p->bench(frame, time, tx);
	};
	return instance;
}

bool Recorder::mark(Trigger reason, Millis time)
{
	if (!input) {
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

void Recorder::bench(const bsw::Frame &frame, Millis ms, bool tx)
{
	Entry entry{};
	entry.ns = ms;
	entry.at = ms;
	entry.channel = frame.bus;
	entry.tx = tx;
	entry.frame.can_id = frame.id;
	entry.frame.len = static_cast<std::uint8_t>(frame.length);
	std::memcpy(entry.frame.data, frame.data.data(), frame.length);
	if (input) {
		submit(entry);
	} else {
		// 离线回放不受总线时序约束，写满磁盘应明确失败，不允许静默丢帧。
		++captured;
		if (!append(entry)) {
			throw std::runtime_error("CAN replay recording failed");
		}
	}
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
			++errors;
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

void Recorder::capture(std::stop_token stop)
{
	pollfd descriptor{input->get(), POLLIN, 0};
	while (!stop.stop_requested()) {
		const auto count = poll(&descriptor, 1, 50);
		if (count < 0 && errno == EINTR) {
			continue;
		}
		if (count < 0 || (descriptor.revents & (POLLHUP | POLLNVAL | POLLERR))) {
			++errors;
			break;
		}
		if (count > 0) {
			for (unsigned i = 0; i < 256 && receive(); ++i) {
			}
		}
	}
	// 总线可能持续有流量，退出时有界排空，不能无限阻塞关机。
	for (unsigned i = 0; i < 8192; ++i) {
		if (!receive()) {
			return;
		}
	}
	++errors;
}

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
	return out.str();
}

void Recorder::finish(Millis time)
{
	if (finished) {
		return;
	}
	finished = true;
	const auto stopped = input ? Incident::now() : time;
	if (reader.joinable()) {
		reader.request_stop();
		reader.join();
	}
	queue.close();
	if (writer.joinable()) {
		writer.join();
	} else if (file && fdatasync(file->get())) {
		++errors;
	}
	incident.finish(stopped);
}

Recorder::~Recorder()
{
	finish();
}
}
