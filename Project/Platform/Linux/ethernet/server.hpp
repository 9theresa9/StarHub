#pragma once
#include "Platform/Linux/ethernet/network.hpp"
#include "Config/network.hpp"
#include "BSW/Communication/someip.hpp"
#include "BSW/Diagnostics/doip.hpp"
#include <optional>
#include <functional>

namespace cp { struct EthernetPort; }
namespace cp::host {
using KeyConflict = std::function<bool(const bsw::Key &)>;

/** @brief 每端口一个单连接接收器。半帧、待发数据和协议状态同生共灭。 */
template<class SessionType>
class Endpoint {
	int ep;
	Fd listener;
	std::function<SessionType()> create;
	// 最短帧头 8 字节。一次增加 128 字节，含上轮半帧最多完成 16 帧。
	static constexpr std::size_t batch = 16, max_reply = 256;
	struct Client {
		Fd socket;
		SessionType session;
		std::array<std::uint8_t, 512> input{};
		std::size_t used = 0, sent = 0;
		std::array<std::uint8_t, batch * max_reply> output{};
		std::size_t pending = 0;
		Millis deadline;
		Client(int fd, Millis until, const std::function<SessionType()> &factory)
			: socket(fd), session(factory()), deadline(until) {}
	};
	std::optional<Client> client;
	void flush(bool resumed);
public:
	std::uint64_t batches = 0, frames = 0, timeouts = 0, oversize = 0;
	Endpoint(std::uint16_t port, int poller, const EthernetConfig &config, std::function<SessionType()> factory);
	void close();
	template<class Handler>
	void cycle(const EthernetPort &rt, int ready, Handler handle);
};

class EthernetServer {
	KeyConflict conflict;
	std::string path;
	bsw::KeyM keys;
	bsw::EthernetStats stats;
	std::optional<Endpoint<bsw::SomeIp>> someip;
	std::optional<Endpoint<bsw::DoIP>> doip;
	std::optional<DiscoverySocket> discovery;
public:
	EthernetServer(const EthernetConfig &config, KeyConflict check_key, int poller);
	bool install(std::unique_ptr<bsw::Key> candidate);
	void cycle(const EthernetPort &rt, int ready);
	std::string status() const;
};
}
