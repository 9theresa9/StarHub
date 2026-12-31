#include "Platform/Linux/communication/client.hpp"
#include "RTE/runtime.hpp"
#include <cassert>
#include <chrono>
#include <stdexcept>
#include <thread>

namespace {
using namespace cp::host;

/** @brief 在内存中模拟对端，只确认真实编码后的登录和上传。 */
struct MemoryTransport final : Transport {
	Outcome exchange(Exchange &message) override
	{
		if (!message.request.starts_with("NCU1 bench ") || message.request.find(" lat=") != std::string::npos) {
			return Outcome::rejected;
		}
		const auto command = message.request.find(' ', 11);
		if (command == std::string::npos) {
			return Outcome::failed;
		}
		const auto prefix = message.request.substr(0, command + 1);
		const auto body = message.request.substr(command + 1);
		const auto reply = body == "LOGIN" ? "LOGIN_OK" : body == "UPLOAD 1 0 sample" ? "ACK 1" : "INVALID";
		return message.matches(prefix + reply) ? Outcome::accepted : Outcome::rejected;
	}
};

/** @brief 模拟已打开设备在首次交换时离线。 */
struct Disconnected final : Transport {
	Outcome exchange(Exchange &) override
	{
		return Outcome::failed;
	}
};

/** @brief 首次返回断开的实例，重连后沿用同一个会话协议。
 * @return 工厂重新创建的独占通道
 */
std::unique_ptr<Transport> reconnect_memory(const CommunicationConfig &)
{
	static bool first = true;
	if (first) {
		first = false;
		return std::make_unique<Disconnected>();
	}
	return std::make_unique<MemoryTransport>();
}

/** @brief 登录失败后保留队头，重连前禁止重发，仅由匹配的业务确认出队。 */
void check_reconnect()
{
	using namespace cp;
	CommunicationConfig config{};
	config.driver = {"reconnect", false, false, 0, reconnect_memory};
	config.device = "bench";
	bsw::NvM memory;
	assert(memory.push("sample"));
	Runtime runtime(memory, [] { return false; });
	runtime.enable_transport(false, CommandPolicy::disabled);
	SessionClient client(config);
	const auto cycle = [&] {
		client.update(runtime);
		runtime.dispatch();
		client.flush(runtime, 1, 1);
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	};
	const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
	while (!client.failure_count() && std::chrono::steady_clock::now() < deadline) {
		cycle();
	}
	assert(client.failure_count() == 1 && memory.pending.size() == 1);
	runtime.advance(999);
	cycle();
	assert(client.retrying(999) && !client.retrying(1000));
	assert(memory.pending.size() == 1);
	runtime.advance(1000);
	while (!memory.pending.empty() && std::chrono::steady_clock::now() < deadline) {
		cycle();
	}
	assert(memory.pending.empty());
	assert(client.status().find("confirmed=2 rejected=0 failures=1") != std::string::npos);
}

/** @brief 创建无网络依赖的测试对端。
 * @return 测试会话独占的实例
 */
std::unique_ptr<Transport> open_memory(const CommunicationConfig &)
{
	return std::make_unique<MemoryTransport>();
}
}

/** @brief 注入新驱动，沿用正式的请求编码、隐私裁剪、持久确认和 ACK 处理。
 * @return 全部断言通过时为零
 */
int main()
{
	using namespace cp;
	using namespace cp::host;
	check_reconnect();
	const auto check_driver = [](std::string_view name, bool enabled, int port) {
		try {
			const auto driver = transport_driver(name);
			assert(enabled && driver.open && driver.default_port == port);
			assert(driver.tls == (port != 0) && driver.network == (port != 0));
		} catch (const std::invalid_argument &) {
			assert(!enabled);
		}
	};
	check_driver("https", NCU_WITH_HTTPS, 443);
	check_driver("mqtts", NCU_WITH_MQTTS, 8883);
	check_driver("ble", NCU_WITH_BLE, 0);
	CommunicationConfig config{};
	config.driver = {"memory", false, false, 0, open_memory};
	config.device = "bench";
	bsw::NvM memory;
	assert(memory.push("sample lat=123"));
	Runtime runtime(memory, [] { return false; });
	runtime.enable_transport(config.driver.network, CommandPolicy::disabled);
	SessionClient client(config);
	client.update(runtime);
	runtime.dispatch();
	client.flush(runtime, 1, 0);
	assert(client.status().find("request_peak=0") != std::string::npos);
	const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
	while (!memory.pending.empty() && std::chrono::steady_clock::now() < deadline) {
		client.update(runtime);
		runtime.dispatch();
		client.flush(runtime, 1, 1);
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}
	assert(memory.pending.empty());
	assert(client.status().find("transport=memory confirmed=2 rejected=0 failures=0") != std::string::npos);
	try {
		static_cast<void>(transport_driver("unknown"));
		assert(false);
	} catch (const std::invalid_argument &) {
		return 0;
	}
	return 1;
}
