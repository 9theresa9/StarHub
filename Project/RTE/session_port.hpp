#pragma once
#include "RTE/ports.hpp"
#include <string>
#include <string_view>

namespace cp {
enum class MessageKind { login, heartbeat, upload, poll };
struct SessionRequest {
	MessageKind kind;
	std::uint64_t sequence = 0;
	unsigned retry = 0;
	std::string record{};
};

/** @brief 通信适配层只可操作当前会话，不直接持有车辆、诊断或存储组件。 */
struct SessionPort {
	virtual ~SessionPort() = default;
	virtual Millis time_ms() const = 0;
	virtual bool transport_ready() const = 0;
	virtual bool current_request(const SessionRequest &request) const = 0;
	virtual std::optional<SessionRequest> take_request() = 0;
	virtual std::optional<SessionRequest> command_poll() const = 0;
	virtual bool accept_command(std::uint64_t previous, std::string_view text) = 0;
	virtual bool link(bool up) = 0;
	virtual bool login() = 0;
	virtual bool ack(std::uint64_t seq) = 0;
};
}
