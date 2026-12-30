#include "Platform/Linux/os/reactor.hpp"
#include "Platform/Linux/modem/manager.hpp"
#include "Platform/Linux/ble/bluez.hpp"
#include "Platform/Linux/recorder/recorder.hpp"
#include "Platform/Linux/ethernet/server.hpp"
#include "Platform/Linux/os/fd.hpp"
#include "Platform/Linux/bench/commands.hpp"
#include "Platform/Linux/can/socketcan.hpp"
#include "Platform/Linux/ipc/controller.hpp"
#include "Platform/Linux/storage/checkpoint.hpp"
#include "Platform/Linux/os/settings.hpp"
#include "Platform/Linux/can/cantp.hpp"
#include "Platform/Linux/os/supervision.hpp"
#include "Platform/Linux/os/fault_log.hpp"
#include "Platform/Linux/communication/client.hpp"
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
/** @brief 事件循环单写者。每轮每个就绪源最多消费一帧，慢客户端不阻塞收帧。 */
int serve(Runtime &rt, Storage &storage, const Settings &settings)
{
	sigset_t mask;
	sigemptyset(&mask);
	sigaddset(&mask, SIGINT);
	sigaddset(&mask, SIGTERM);
	if (settings.communication) {
		sigaddset(&mask, SIGHUP);
	}
	check(sigprocmask(SIG_BLOCK, &mask, nullptr));
	Fd ep(epoll_create1(EPOLL_CLOEXEC));
	Fd signals(signalfd(-1, &mask, SFD_CLOEXEC | SFD_NONBLOCK));
	Fd clock(timerfd_create(CLOCK_MONOTONIC, TFD_CLOEXEC | TFD_NONBLOCK));
	watch(ep.get(), clock.get());
	watch(ep.get(), signals.get());
	Supervisor supervisor;
	auto recorder = Recorder::attach(rt, settings);
	EthernetServer ethernet(settings.ethernet, storage, ep.get());
	std::optional<Bluez> ble;
	if (settings.battery_sensor) {
		ble.emplace(*settings.ble_path);
	}
	std::optional<Manager> modem;
	if (settings.modem) {
		modem.emplace(*settings.modem);
	}
	std::optional<SessionClient> communication;
	if (settings.communication) {
		rt.enable_transport(settings.communication->requires_network(), settings.commands);
		communication.emplace(*settings.communication);
	}
	std::optional<FaultLog> log;
	if (settings.log_dir) {
		log.emplace(settings.log_dir->c_str());
		rt.fault_sink = [&](Millis ms, Fault fault, bool active) { log->post(ms, fault, active); };
	}
	std::optional<Fd> rx, tx, listener, peer, tp;
	if (settings.with_bus) {
		rx.emplace(socket(AF_CAN, SOCK_RAW | SOCK_NONBLOCK | SOCK_CLOEXEC, CAN_RAW));
		tx.emplace(socket(AF_CAN, SOCK_RAW | SOCK_NONBLOCK | SOCK_CLOEXEC, CAN_RAW));
		bind_can(rx->get(), "vcan0", false);
		bind_can(tx->get(), "vcan1", true);
		watch(ep.get(), rx->get());
		watch(ep.get(), tx->get());
		if (settings.isotp) {
			tp.emplace(socket(AF_CAN, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, CAN_ISOTP));
			bind_isotp(tp->get());
			watch(ep.get(), tp->get());
		}
		rt.set_transmitter([&](const bsw::Frame &frame) {
			return write_can(tx->get(), frame);
		});
	}
	supervisor.configure(settings, clock.get());
	if (settings.backend == Backend::vcan) {
		std::cout << "VCAN READY" << std::endl;
	} else {
		listener.emplace(socket(AF_UNIX, SOCK_SEQPACKET | SOCK_NONBLOCK | SOCK_CLOEXEC, 0));
		bind_local(listener->get(), settings.socket_name);
		watch(ep.get(), listener->get());
		if (!settings.with_bus) {
			rt.set_transmitter([&](const bsw::Frame &frame) {
				const bool sent = peer && send_packet(peer->get(), render(frame));
				if (sent && recorder) {
					recorder->bench(frame, rt.time_ms(), true);
				}
				return sent;
			});
		}
		std::cout << "SERVICE READY" << std::endl;
	}
	supervisor.ready();
	auto disconnect = [&] {
		rt.reset_controller();
		peer.reset();
		if (!communication) {
			rt.link(false);
		}
	};
	auto start = std::chrono::steady_clock::now();
	auto last_cycle = start;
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
			if (log) {
				rt.log_drops = log->lost();
			}
			bool reply = false, accepted = false;
			if (fd == signals.get()) {
				signalfd_siginfo info{};
				const auto bytes = read(fd, &info, sizeof(info));
				if (bytes < 0 && (errno == EAGAIN || errno == EINTR)) {
					continue;
				}
				if (bytes != sizeof(info)) {
					throw std::runtime_error("signal read failed");
				}
				if (info.ssi_signo == SIGHUP && communication) {
					communication->reload();
				} else {
					storage.commit();
					supervisor.stopping();
					if (recorder) {
						recorder->finish();
						std::cout << recorder->status() << std::endl;
					}
					rt.status();
					std::cout << rt.output.back() << std::endl;
					return 0;
				}
			} else if (fd == clock.get()) {
				std::uint64_t ticks;
				const auto bytes = read(fd, &ticks, sizeof(ticks));
				if (bytes == sizeof(ticks)) {
					supervisor.sample(ticks);
				} else if (bytes >= 0 || (errno != EAGAIN && errno != EINTR)) {
					throw std::runtime_error("timer read failed");
				}
			} else if (tp && fd == tp->get()) {
				if (!dispatch_isotp(fd, rt)) {
					++rt.tp_errors;
				}
			} else if (rx && (fd == rx->get() || fd == tx->get())) {
				if (auto input = read_can(fd, settings.isotp)) {
					if (auto event = std::get_if<bsw::BusEvent>(&*input)) {
						rt.bus_event(fd == rx->get() ? 'A' : 'B', *event);
					} else if (fd == rx->get()) {
						rt.can(std::get<bsw::Frame>(*input));
					}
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
					const auto input = n < 128 ? std::string_view(buffer, static_cast<std::size_t>(n)) : std::string_view{};
					if (input == "SCHED") {
						rt.output.push_back(supervisor.status());
						accepted = true;
					} else if (input == "ETH") {
						rt.output.push_back(ethernet.status());
						accepted = true;
					} else if (input == "KEY RELOAD") {
						accepted = ethernet.reload();
					} else if (input == "CERT") {
						rt.output.push_back(communication ? communication->certificate_status() : "CERT state=DISABLED");
						accepted = true;
					} else if (input == "CERT RELOAD") {
						accepted = communication && communication->reload();
					} else if (input == "COMM" || input == "CLOUD") {
						const auto state = communication ? communication->status() : "transport=disabled";
						rt.output.push_back(std::string(input) + " " + state);
						accepted = true;
					} else {
						accepted = !input.empty() && command(rt, input, true);
					}
				}
			}
			if (ble) {
				ble->update(rt);
			}
			if (modem) {
				modem->update(rt);
				rt.dispatch();
			}
			if (communication) {
				communication->update(rt);
			}
			rt.dispatch();
			ethernet.cycle(rt, fd);
			const bool periodic = fd == clock.get();
			bool healthy = false;
			if (periodic) {
				const auto completed = std::chrono::steady_clock::now();
				const auto gap = std::chrono::duration_cast<std::chrono::milliseconds>(completed - last_cycle);
				healthy = rt.checkpoint(static_cast<Millis>(gap.count()));
				last_cycle = completed;
			}
			storage.commit();
			if (communication) {
				communication->flush(rt);
			}
			for (const auto &message : rt.output) {
				if (peer && !send_packet(peer->get(), message)) {
					disconnect();
				}
			}
			rt.output.clear();
			if (peer && reply && !send_packet(peer->get(), accepted ? "OK" : "REJECTED")) {
				disconnect();
			}
			if (periodic) {
				supervisor.complete(healthy);
			}
		}
	}
}
}
