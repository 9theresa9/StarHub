#include "Platform/Linux/os/reactor.hpp"
#include "Platform/Linux/os/fd.hpp"
#include "Platform/Linux/bench/commands.hpp"
#include "Platform/Linux/can/socketcan.hpp"
#include "Platform/Linux/ipc/controller.hpp"
#include "Platform/Linux/storage/checkpoint.hpp"
#include "Platform/Linux/os/settings.hpp"
#include <cerrno>
#include <chrono>
#include <csignal>
#include <iostream>
#include <linux/can/raw.h>
#include <linux/can.h>
#include <stdexcept>
#include <sys/epoll.h>
#include <sys/signalfd.h>
#include <sys/socket.h>
#include <sys/timerfd.h>
#include <unistd.h>

namespace cp::host {
static void watch(int ep, int fd)
{
	epoll_event event{};
	event.events = EPOLLIN;
	event.data.fd = fd;
	check(epoll_ctl(ep, EPOLL_CTL_ADD, fd, &event));
}

/** @brief 事件循环单写者。每轮每个就绪源最多消费一帧，慢客户端不阻塞收帧。 */
int serve(Runtime &rt, Storage &storage, const Settings &settings)
{
	sigset_t mask;
	sigemptyset(&mask);
	sigaddset(&mask, SIGINT);
	sigaddset(&mask, SIGTERM);
	check(sigprocmask(SIG_BLOCK, &mask, nullptr));
	Fd ep(epoll_create1(EPOLL_CLOEXEC));
	Fd signals(signalfd(-1, &mask, SFD_CLOEXEC | SFD_NONBLOCK));
	Fd clock(timerfd_create(CLOCK_MONOTONIC, TFD_CLOEXEC | TFD_NONBLOCK));
	itimerspec period{{0, 50000000}, {0, 50000000}};
	check(timerfd_settime(clock.get(), 0, &period, nullptr));
	watch(ep.get(), clock.get());
	watch(ep.get(), signals.get());
	std::optional<Fd> rx, tx, listener, peer;
	if (settings.with_bus) {
		rx.emplace(socket(AF_CAN, SOCK_RAW | SOCK_NONBLOCK | SOCK_CLOEXEC, CAN_RAW));
		tx.emplace(socket(AF_CAN, SOCK_RAW | SOCK_NONBLOCK | SOCK_CLOEXEC, CAN_RAW));
		bind_can(rx->get(), "vcan0", false);
		bind_can(tx->get(), "vcan1", true);
		watch(ep.get(), rx->get());
		rt.set_transmitter([&](const bsw::Frame &frame) {
			return write_can(tx->get(), frame);
		});
	}
	if (settings.backend == Backend::vcan) {
		std::cout << "VCAN READY" << std::endl;
	} else {
		listener.emplace(socket(AF_UNIX, SOCK_SEQPACKET | SOCK_NONBLOCK | SOCK_CLOEXEC, 0));
		bind_local(listener->get(), settings.socket_name);
		watch(ep.get(), listener->get());
		if (!settings.with_bus) {
			rt.set_transmitter([&](const bsw::Frame &frame) {
				return peer && send_packet(peer->get(), render(frame));
			});
		}
		std::cout << "SERVICE READY" << std::endl;
	}
	auto disconnect = [&] {
		peer.reset();
		rt.link(false);
	};
	auto start = std::chrono::steady_clock::now();
	std::array<epoll_event, 8> ready{};
	for (;;) {
		int count = epoll_wait(ep.get(), ready.data(), static_cast<int>(ready.size()), -1);
		if (count < 0 && errno == EINTR) {
			continue;
		}
		check(count);
		for (int i = 0; i < count; ++i) {
			int fd = ready[static_cast<std::size_t>(i)].data.fd;
			auto elapsed = std::chrono::steady_clock::now() - start;
			rt.advance(static_cast<Millis>(std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count()));
			bool reply = false, accepted = false;
			if (fd == signals.get()) {
				storage.commit();
				rt.status();
				std::cout << rt.output.back() << std::endl;
				return 0;
			} else if (fd == clock.get()) {
				std::uint64_t ticks;
				if (read(fd, &ticks, sizeof(ticks)) != sizeof(ticks) && errno != EAGAIN && errno != EINTR) {
					throw std::runtime_error("timer read failed");
				}
			} else if (rx && fd == rx->get()) {
				if (auto frame = read_can(fd)) {
					rt.can(*frame);
				}
			} else if (listener && fd == listener->get()) {
				if (accept_controller(fd, peer)) {
					watch(ep.get(), peer->get());
				}
			} else if (peer && fd == peer->get()) {
				char buffer[128];
				auto n = recv(fd, buffer, sizeof(buffer), MSG_TRUNC);
				if (n < 0 && (errno == EAGAIN || errno == EINTR)) {
					// 仍需送出本次调度产生的心跳和事件。
				} else if (n <= 0) {
					disconnect();
				} else {
					reply = true;
					accepted = n < 128 && command(rt, {buffer, static_cast<std::size_t>(n)}, true);
				}
			}
			rt.dispatch();
			storage.commit();
			for (const auto &message : rt.output) {
				if (peer && !send_packet(peer->get(), message)) {
					disconnect();
				}
			}
			rt.output.clear();
			if (peer && reply && !send_packet(peer->get(), accepted ? "OK" : "REJECTED")) {
				disconnect();
			}
		}
	}
}
}
