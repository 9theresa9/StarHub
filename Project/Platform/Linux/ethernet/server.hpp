#pragma once
#include "Platform/Linux/os/fd.hpp"
#include "Platform/Linux/os/settings.hpp"
#include "BSW/Communication/someip.hpp"
#include "BSW/Diagnostics/doip.hpp"
#include <optional>

namespace cp { class Runtime; }
namespace cp::host {
class Storage;

/** @brief 每端口一个单连接接收器。半帧、待发数据和协议状态同生共灭。 */
template<class SessionType>
class Endpoint {
	int ep;
	Fd listener;
	struct Client {
		Fd socket;
		SessionType session{};
		std::array<std::uint8_t, 512> input{};
		std::size_t used = 0, sent = 0;
		bsw::Bytes output;
		Millis deadline;
		Client(int fd, Millis until) : socket(fd), deadline(until) {}
	};
	std::optional<Client> client;
	void flush(bool resumed);
public:
	explicit Endpoint(std::uint16_t port, int poller);
	void close();
	template<class Handler>
	void cycle(const Runtime &rt, int ready, Handler handle);
};

class EthernetServer {
	const Storage &storage;
	std::string path;
	bsw::KeyM keys;
	bsw::EthernetStats stats;
	std::optional<Endpoint<bsw::SomeIp>> someip;
	std::optional<Endpoint<bsw::DoIP>> doip;
public:
	EthernetServer(const EthernetConfig &config, const Storage &state, int poller);
	bool reload();
	void cycle(const Runtime &rt, int ready);
	std::string status() const;
};
}
