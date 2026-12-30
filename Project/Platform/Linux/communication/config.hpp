#pragma once
#include <string>

namespace cp::host {
enum class Protocol { https, mqtts, ble };

struct GattEndpoint {
	std::string device_path, characteristic, key_file;
};

struct CommunicationConfig {
	Protocol protocol;
	std::string host;
	int port;
	std::string device, ca, certificate, private_key;
	bool location;
	unsigned reload_seconds = 60;
	GattEndpoint gatt{};
	bool requires_network() const { return protocol != Protocol::ble; }
};
}
