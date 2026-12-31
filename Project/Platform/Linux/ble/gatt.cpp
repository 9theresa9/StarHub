#include "Platform/Linux/ble/connection.hpp"
#include "Platform/Linux/communication/transport.hpp"
#include "Platform/Linux/storage/files.hpp"
#include "BSW/Security/csm.hpp"
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <thread>

namespace cp::host {
namespace {
constexpr auto service = "org.bluez";
constexpr auto characteristic = "org.bluez.GattCharacteristic1";
constexpr std::string_view endpoint_uuid = "95bda94e-e2ee-40bd-8315-d5c7717006ca";
using Clock = std::chrono::steady_clock;

struct Message {
	sd_bus_message *value = nullptr;
	~Message() { sd_bus_message_unref(value); }
};

/** @brief 透明传输经过认证加密的业务消息，分片序号从零开始，每片需 ATT 应答。 */
class Gatt final : public Transport {
	const GattEndpoint endpoint;
	bsw::Key key;

	bool write(sd_bus *bus, std::string_view data) const
	{
		Message call;
		return sd_bus_message_new_method_call(bus, &call.value, service, endpoint.characteristic.c_str(),
				characteristic, "WriteValue") >= 0 &&
			sd_bus_message_append_array(call.value, 'y', data.data(), data.size()) >= 0 &&
			sd_bus_message_append(call.value, "a{sv}", 1, "type", "s", "request") >= 0 &&
			sd_bus_call(bus, call.value, 0, nullptr, nullptr) >= 0;
	}

	Outcome receive(sd_bus *bus, Exchange &message, Clock::time_point deadline) const
	{
		while (Clock::now() < deadline) {
			Message reply;
			const void *data = nullptr;
			std::size_t size = 0;
			if (sd_bus_call_method(bus, service, endpoint.characteristic.c_str(), characteristic,
			    "ReadValue", nullptr, &reply.value, "a{sv}", 0) < 0 ||
			    sd_bus_message_read_array(reply.value, 'y', &data, &size) <= 0) {
				return Outcome::failed;
			}
			if (size == 0) {
				std::this_thread::sleep_for(std::chrono::milliseconds(50));
				continue;
			}
			if (size > 300 || Clock::now() >= deadline) {
				return Outcome::rejected;
			}
			const auto plain = bsw::unprotect({static_cast<const char *>(data), size}, &key);
			return message.matches(plain) ? Outcome::accepted : Outcome::rejected;
		}
		return Outcome::rejected;
	}

public:
	explicit Gatt(const GattEndpoint &config) : endpoint(config)
	{
		load_secret(endpoint.key_file.c_str(), key.bytes());
	}

	Outcome exchange(Exchange &message) override
	{
		const auto deadline = Clock::now() + std::chrono::milliseconds(2200);
		DeviceConnection device;
		if (device.connect(endpoint.device_path.c_str()) != PeripheralState::ready) {
			return Outcome::failed;
		}
		const auto path = endpoint.characteristic.c_str();
		char *uuid = nullptr;
		if (sd_bus_get_property_string(device.bus, service, path, characteristic, "UUID", nullptr, &uuid) < 0) {
			return Outcome::failed;
		}
		const bool valid = uuid && endpoint_uuid == uuid;
		std::free(uuid);
		if (!valid) {
			return Outcome::failed;
		}
		std::uint16_t mtu = 23;
		if (sd_bus_get_property_trivial(device.bus, service, path, characteristic, "MTU", nullptr, 'q', &mtu) < 0) {
			mtu = 23;
		}
		if (mtu < 23) {
			return Outcome::failed;
		}
		const auto capacity = std::min<std::size_t>(mtu - 5U, 510);
		const auto block = bsw::protect(message.request, &key);
		const auto count = (block.size() + capacity - 1) / capacity;
		if (count > 255) {
			return Outcome::failed;
		}
		for (std::size_t i = 0; i < count; ++i) {
			std::string frame{static_cast<char>(i), static_cast<char>(count)};
			frame.append(block, i * capacity, capacity);
			if (Clock::now() >= deadline || !write(device.bus, frame)) {
				return Outcome::failed;
			}
		}
		return receive(device.bus, message, deadline);
	}
};
}

/** @brief 将统一配置转换为 GATT 端点。
 * @param[in] config 启动时校验过的传输配置
 * @return 通信线程独占的 GATT 实例
 */
std::unique_ptr<Transport> make_gatt(const CommunicationConfig &config)
{
	return std::make_unique<Gatt>(config.gatt);
}
}
