#pragma once
#include <memory>
#include <string>
#include <string_view>

namespace cp::host {
struct Transport;
struct CommunicationConfig;

/** @brief 装配时确定传输能力，业务会话只持有已选的创建函数。 */
struct TransportDriver {
	std::string name;
	bool network = false;
	bool tls = false;
	int default_port = 0;
	std::unique_ptr<Transport> (*open)(const CommunicationConfig &) = nullptr;
};

TransportDriver transport_driver(std::string_view name);

struct GattEndpoint {
	std::string device_path, characteristic, key_file;
};

struct CommunicationConfig {
	TransportDriver driver;
	std::string host;
	int port = 0;
	std::string device, ca, certificate, private_key;
	bool location = false;
	unsigned reload_seconds = 60;
	GattEndpoint gatt{};
};
}
