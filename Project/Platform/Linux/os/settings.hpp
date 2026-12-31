#pragma once
#include "Platform/Linux/communication/config.hpp"
#include "RTE/ports.hpp"
#include "Config/network.hpp"
#include "Config/schedule.hpp"
#include <map>
#include <memory>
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

struct RecorderConfig {
	std::string folder;
	std::size_t limit;
	unsigned files;
	unsigned pre_ms, post_ms, event_frames;
};

struct ModemConfig {
	std::string interface, uuid;
};

class RouteStore;
struct Settings {
	CommandPolicy commands = CommandPolicy::disabled;
	bool virtual_ble = false, battery_sensor = false;
	std::optional<std::string> ble_path;
	bool virtual_modem = false;
	std::optional<ModemConfig> modem;
	std::optional<RecorderConfig> recorder;
	EthernetConfig ethernet;
	std::chrono::milliseconds tick = config::tick, stop_budget = config::stop_budget;
	std::optional<unsigned> cpu, rr_priority, phc;
	Backend backend = Backend::replay;
	bool with_bus = false;
	bool isotp = false, monitor_enabled = false;
	std::string socket_name = "ncu-tbox";
	std::map<char, std::string> signals;
	std::optional<std::string> routes, route_state;
	std::shared_ptr<RouteStore> route_store;
	std::optional<std::string> log_dir;
	std::optional<std::string> outbox;
	std::optional<std::string> key_file;
	std::optional<ImageFiles> firmware;
	std::optional<CommunicationConfig> communication;
};

Settings read_settings();
}
