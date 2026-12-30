#pragma once
#include "Platform/Linux/communication/config.hpp"
#include "RTE/ports.hpp"
#include <optional>
#include <cstdint>
#include <string>

namespace cp::host {
enum class Backend { replay, service, vcan };

struct ImageFiles {
	std::string image;
	std::string signature;
	std::string public_key;
};

struct EthernetConfig {
	std::uint16_t someip = 0, doip = 0;
	std::string secret;
	std::uint16_t sd = 0, vlan = 0;
	std::string interface{};
};

struct RecorderConfig {
	std::string folder;
	std::size_t limit;
	unsigned files;
	unsigned pre_ms, post_ms, event_frames;
};

struct ModemConfig {
	std::string interface, uuid;
};

struct Settings {
	CommandPolicy commands = CommandPolicy::disabled;
	bool virtual_ble = false, battery_sensor = false;
	std::optional<std::string> ble_path;
	bool virtual_modem = false;
	std::optional<ModemConfig> modem;
	std::optional<RecorderConfig> recorder;
	EthernetConfig ethernet;
	std::optional<unsigned> cpu, rr_priority;
	Backend backend = Backend::replay;
	bool with_bus = false;
	bool isotp = false;
	std::string socket_name = "ncu-tbox";
	std::optional<std::string> signals;
	std::optional<std::string> log_dir;
	std::optional<std::string> outbox;
	std::optional<std::string> key_file;
	std::optional<ImageFiles> firmware;
	std::optional<CommunicationConfig> communication;
};

Settings read_settings();
}
