#include "Platform/Linux/os/settings.hpp"
#include <algorithm>
#include <charconv>
#include <cstdlib>
#include <stdexcept>

namespace cp::host {
static std::optional<std::string> environment(const char *name)
{
	if (const auto *value = std::getenv(name)) {
		return std::string(value);
	}
	return std::nullopt;
}

static bool identifier(std::string_view text, bool hostname)
{
	return !text.empty() && text.size() <= (hostname ? 253U : 48U) &&
		std::all_of(text.begin(), text.end(), [hostname](char c) {
			return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
			       (c >= '0' && c <= '9') || c == '-' || c == (hostname ? '.' : '_');
		});
}

static std::optional<CommunicationConfig> communication_config(const Settings &settings)
{
	const auto legacy = environment("NCU_CLOUD");
	auto mode = environment("NCU_TRANSPORT");
	if (legacy && (mode || (*legacy != "https" && *legacy != "mqtts"))) {
		throw std::invalid_argument("select one transport");
	}
	if (!mode) {
		mode = legacy;
	}
	const auto characteristic = environment("NCU_BLE_ENDPOINT");
	const auto key = environment("NCU_BLE_KEY");
	if (mode != "ble" && (characteristic || key)) {
		throw std::invalid_argument("GATT endpoint requires BLE transport");
	}
	if (!mode || mode == "ble") {
		for (const auto *name : {"NCU_CLOUD_HOST", "NCU_CLOUD_PORT", "NCU_TLS_CA",
					  "NCU_TLS_CERT", "NCU_TLS_KEY", "NCU_TLS_RELOAD_SEC"}) {
			if (environment(name)) {
				throw std::invalid_argument("IP configuration requires HTTPS or MQTTS");
			}
		}
	}
	const auto device = environment("NCU_DEVICE_ID");
	const auto location = environment("NCU_LOCATION");
	const auto legacy_location = environment("NCU_CLOUD_LOCATION");
	if (!mode && !device && !location && !legacy_location) {
		return {};
	}
	const auto share = location.value_or(legacy_location.value_or("0"));
	if (!mode || settings.backend != Backend::service || !settings.outbox || settings.outbox->empty() ||
	    !settings.key_file || !device || !identifier(*device, false) || (location && legacy_location) ||
	    (share != "0" && share != "1")) {
		throw std::invalid_argument("invalid communication configuration");
	}
	CommunicationConfig cfg{};
	cfg.device = *device;
	cfg.location = share == "1";
	if (*mode == "ble") {
		// 只允许指定设备下形如 service000a/char000b 的特征，禁止跨设备路径。
		const std::string_view hex = "0123456789abcdefABCDEF";
		if (!settings.ble_path || !characteristic || characteristic->size() != 20 ||
		    !characteristic->starts_with("service") || characteristic->compare(11, 5, "/char") ||
		    characteristic->substr(7, 4).find_first_not_of(hex) != std::string::npos ||
		    characteristic->substr(16).find_first_not_of(hex) != std::string::npos ||
		    !key || !key->starts_with('/') || key == settings.key_file || legacy_location) {
			throw std::invalid_argument("invalid BLE endpoint or key");
		}
		cfg.protocol = Protocol::ble;
		cfg.gatt = {*settings.ble_path, *settings.ble_path + "/" + *characteristic, *key};
		return cfg;
	}
	if (*mode != "https" && *mode != "mqtts") {
		throw std::invalid_argument("unsupported transport");
	}
	const bool https = *mode == "https";
	cfg.protocol = https ? Protocol::https : Protocol::mqtts;
	cfg.host = environment("NCU_CLOUD_HOST").value_or("");
	cfg.ca = environment("NCU_TLS_CA").value_or("");
	cfg.certificate = environment("NCU_TLS_CERT").value_or("");
	cfg.private_key = environment("NCU_TLS_KEY").value_or("");
	const auto port = environment("NCU_CLOUD_PORT").value_or(https ? "443" : "8883");
	const auto end = port.data() + port.size();
	const auto result = std::from_chars(port.data(), end, cfg.port);
	if (result.ec != std::errc{} || result.ptr != end || cfg.port < 1 || cfg.port > 65535 ||
	    !identifier(cfg.host, true)) {
		throw std::invalid_argument("invalid cloud configuration");
	}
	if (auto interval = environment("NCU_TLS_RELOAD_SEC")) {
		const auto last = interval->data() + interval->size();
		const auto parsed = std::from_chars(interval->data(), last, cfg.reload_seconds);
		if (parsed.ec != std::errc{} || parsed.ptr != last || cfg.reload_seconds > 60 ||
		    (cfg.reload_seconds != 0 && cfg.reload_seconds < 5)) {
			throw std::invalid_argument("invalid TLS reload interval");
		}
	}
	return cfg;
}

static std::optional<unsigned> number_option(const char *name, unsigned low, unsigned high)
{
	const auto text = environment(name);
	if (!text) {
		return {};
	}
	unsigned value = 0;
	const auto end = text->data() + text->size();
	const auto parsed = std::from_chars(text->data(), end, value);
	if (parsed.ec != std::errc{} || parsed.ptr != end || value < low || value > high) {
		throw std::invalid_argument(name);
	}
	return value;
}

static std::uint16_t port_number(const char *name)
{
	return static_cast<std::uint16_t>(number_option(name, 1024, 65535).value_or(0));
}

static EthernetConfig ethernet_config(Backend backend)
{
	const auto secret = environment("NCU_SECOC_KEY_FILE");
	const auto device = environment("NCU_VLAN_IFACE");
	EthernetConfig config{port_number("NCU_SOMEIP_PORT"), port_number("NCU_DOIP_PORT"), secret.value_or(""),
		port_number("NCU_SD_PORT"), static_cast<std::uint16_t>(number_option("NCU_VLAN_ID", 1, 4094).value_or(0)),
		device.value_or("")};
	if ((!config.someip && (secret || config.sd || config.vlan || device)) ||
	    ((config.someip || config.doip) && backend != Backend::service) ||
	    (config.someip && (config.someip == config.doip || config.secret.empty())) ||
	    (config.vlan ? config.interface.empty() : device.has_value())) {
		throw std::invalid_argument("invalid Ethernet bench configuration");
	}
	return config;
}

/** @brief 启动时读取一次。显式设置的空路径与缺省值分开处理，避免误入模拟验签。 */
Settings read_settings()
{
	Settings settings;
	const auto mode = environment("NCU_BACKEND").value_or("replay");
	if (mode == "service") {
		settings.backend = Backend::service;
	} else if (mode == "vcan") {
		settings.backend = Backend::vcan;
	} else if (mode != "replay") {
		throw std::invalid_argument("invalid NCU_BACKEND");
	}
	settings.with_bus = settings.backend == Backend::vcan ||
		(settings.backend == Backend::service && environment("NCU_VCAN") == "1");
	const auto tp = environment("NCU_ISOTP").value_or("0");
	if ((tp != "0" && tp != "1") || (tp == "1" && !settings.with_bus)) {
		throw std::invalid_argument("NCU_ISOTP=1 requires vcan");
	}
	settings.isotp = tp == "1";
	if (auto name = environment("NCU_SOCKET")) {
		settings.socket_name = *name;
	}
	const auto ble = environment("NCU_BLE");
	const auto address = environment("NCU_BLE_DEVICE");
	const auto adapter = number_option("NCU_BLE_ADAPTER", 0, 255);
	const bool gatt = environment("NCU_TRANSPORT") == "ble";
	if ((ble == "bluez" || (gatt && !ble)) && settings.backend == Backend::service && address && address->size() == 17) {
		std::string path = "/org/bluez/hci" + std::to_string(adapter.value_or(0)) + "/dev_";
		for (std::size_t i = 0; i < address->size(); ++i) {
			const char c = (*address)[i];
			if (i % 3 == 2 && c == ':') {
				path += '_';
			} else if (i % 3 != 2 && std::string_view("0123456789ABCDEF").find(c) != std::string_view::npos) {
				path += c;
			} else {
				throw std::invalid_argument("invalid BLE address");
			}
		}
		settings.ble_path = path;
		settings.battery_sensor = ble == "bluez";
	} else if (ble == "virtual" && !address && !adapter && settings.backend != Backend::vcan) {
		settings.virtual_ble = true;
	} else if (ble || address || adapter) {
		throw std::invalid_argument("invalid BLE configuration");
	}
	const auto modem = environment("NCU_MODEM");
	const auto interface = environment("NCU_MODEM_IFACE");
	const auto uuid = environment("NCU_MODEM_UUID");
	if (modem == "networkmanager" && settings.backend == Backend::service && interface && uuid &&
	    identifier(*interface, false) && interface->size() < 16 && uuid->size() == 36) {
		for (std::size_t i = 0; i < uuid->size(); ++i) {
			const bool dash = i == 8 || i == 13 || i == 18 || i == 23;
			if (dash ? (*uuid)[i] != '-' : std::string_view("0123456789abcdef").find((*uuid)[i]) == std::string_view::npos) {
				throw std::invalid_argument("invalid modem profile UUID");
			}
		}
		settings.modem = ModemConfig{*interface, *uuid};
	} else if (modem == "virtual" && !interface && !uuid && settings.backend != Backend::vcan) {
		settings.virtual_modem = true;
	} else if (modem || interface || uuid) {
		throw std::invalid_argument("invalid modem configuration");
	}
	const auto directory = environment("NCU_RECORD_DIR");
	const auto kib = number_option("NCU_RECORD_KIB", 4, 1048576);
	const auto copies = number_option("NCU_RECORD_FILES", 0, 64);
	const auto events = number_option("NCU_EVENTS", 0, 1).value_or(0);
	const auto pre = number_option("NCU_EVENT_PRE_MS", 0, 60000);
	const auto post = number_option("NCU_EVENT_POST_MS", 0, 60000);
	const auto frames = number_option("NCU_EVENT_FRAMES", 1, 131072);
	if (!events && (pre || post || frames)) {
		throw std::invalid_argument("event options require NCU_EVENTS=1");
	}
	if (copies == 1) {
		throw std::invalid_argument("recording needs at least two segments or archive mode");
	}
	if (directory && !directory->empty()) {
		settings.recorder = RecorderConfig{*directory, kib.value_or(65536) * 1024U, copies.value_or(8),
			pre.value_or(10000), post.value_or(20000), events ? frames.value_or(32768) : 0};
	} else if (directory || kib || copies || events) {
		throw std::invalid_argument("recording requires a private directory");
	}
	settings.signals = environment("NCU_SIGNALS");
	settings.log_dir = environment("NCU_LOG_DIR");
	if (settings.log_dir && settings.backend == Backend::replay) {
		throw std::invalid_argument("NCU_LOG_DIR requires service or vcan");
	}
	settings.outbox = environment("NCU_OUTBOX");
	settings.key_file = environment("NCU_KEY_FILE");
	const auto image = environment("NCU_IMAGE");
	const auto signature = environment("NCU_SIGNATURE");
	const auto key = environment("NCU_OTA_PUBKEY");
	if (image || signature || key) {
		settings.firmware = ImageFiles{image.value_or(""), signature.value_or(""), key.value_or("")};
	}
	settings.communication = communication_config(settings);
	if (const auto access = environment("NCU_COMMANDS")) {
		if (!settings.communication) {
			throw std::invalid_argument("commands require authenticated transport");
		}
		if (*access == "read") {
			settings.commands = CommandPolicy::read;
		} else if (*access == "manage") {
			settings.commands = CommandPolicy::manage;
		} else if (*access == "bench" && !settings.with_bus) {
			settings.commands = CommandPolicy::bench;
		} else {
			throw std::invalid_argument("invalid command policy");
		}
	}
	settings.ethernet = ethernet_config(settings.backend);
	settings.cpu = number_option("NCU_CPU", 0, 1023);
	settings.rr_priority = number_option("NCU_RR_PRIORITY", 1, 99);
	if (settings.backend == Backend::replay && (settings.cpu || settings.rr_priority)) {
		throw std::invalid_argument("scheduler settings require live service");
	}
	return settings;
}
}
