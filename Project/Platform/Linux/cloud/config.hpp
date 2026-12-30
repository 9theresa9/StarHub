#pragma once
#include <string>

namespace cp::host {
enum class Protocol { https, mqtts };
struct CloudConfig {
	Protocol protocol;
	std::string host;
	int port;
	std::string device, ca, certificate, private_key;
	bool location;
};

void validate_credentials(const CloudConfig &config);
}
