#pragma once
#include "Platform/Linux/cloud/config.hpp"
#include <optional>
#include <string>

namespace cp::host {
enum class Backend { replay, service, vcan };

struct ImageFiles {
	std::string image;
	std::string signature;
	std::string public_key;
};

struct Settings {
	Backend backend = Backend::replay;
	bool with_bus = false;
	bool isotp = false;
	std::string socket_name = "ncu-tbox";
	std::optional<std::string> log_dir;
	std::optional<std::string> outbox;
	std::optional<std::string> key_file;
	std::optional<ImageFiles> firmware;
	std::optional<CloudConfig> cloud;
};

Settings read_settings();
}
