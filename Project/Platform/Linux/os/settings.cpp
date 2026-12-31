#include "Platform/Linux/os/settings.hpp"
#include "Platform/Linux/os/profile.hpp"
#include <algorithm>
#include <charconv>
#include <stdexcept>

namespace cp::host {
namespace {
class SettingsReader {
	Profile environment;
	void select_backend(Settings &settings);
	void peripherals(Settings &settings);
	void modem_config(Settings &settings);
	void recording(Settings &settings);
	void storage(Settings &settings);
	void sessions(Settings &settings);
	void scheduling(Settings &settings);
	std::optional<CommunicationConfig> communication_config(const Settings &settings);
	std::optional<unsigned> number_option(const char *name, unsigned low, unsigned high);
	std::uint16_t port_number(const char *name);
	EthernetConfig ethernet_config(Backend backend);
public:
	Settings read();
};

/** @brief 限制设备名及主机名的字符集。
 * @param[in] text 待检查名称
 * @param[in] hostname 为真时应用主机名规则
 * @return 满足长度和字符约束时返回真
 */
static bool identifier(std::string_view text, bool hostname)
{
	return !text.empty() && text.size() <= (hostname ? 253U : 48U) &&
		std::all_of(text.begin(), text.end(), [hostname](char c) {
			return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
			       (c >= '0' && c <= '9') || c == '-' || c == (hostname ? '.' : '_');
		});
}

/** @brief 组合传输、设备、身份和持久化配置。
 * @param[in] settings 已解析的后端与存储参数
 * @return 禁用时返回空，配置冲突时拒绝启动
 */
std::optional<CommunicationConfig> SettingsReader::communication_config(const Settings &settings)
{
	// 显式拒绝废弃配置，避免旧环境变量被忽略后静默关闭通信或改变定位策略。
	if (environment("NCU_CLOUD") || environment("NCU_CLOUD_LOCATION")) {
		throw std::invalid_argument("retired settings: use NCU_TRANSPORT and NCU_LOCATION");
	}
	const auto mode = environment("NCU_TRANSPORT");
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
	if (!mode && !device && !location) {
		return {};
	}
	const auto share = location.value_or("0");
	if (!mode || settings.backend != Backend::service || !settings.outbox || settings.outbox->empty() ||
	    !settings.key_file || !device || !identifier(*device, false) ||
	    (share != "0" && share != "1")) {
		throw std::invalid_argument("invalid communication configuration");
	}
	CommunicationConfig cfg{};
	cfg.driver = transport_driver(*mode);
	cfg.device = *device;
	cfg.location = share == "1";
	if (*mode == "ble") {
		// 只允许指定设备下形如 service000a/char000b 的特征，禁止跨设备路径。
		const std::string_view hex = "0123456789abcdefABCDEF";
		if (!settings.ble_path || !characteristic || characteristic->size() != 20 ||
		    !characteristic->starts_with("service") || characteristic->compare(11, 5, "/char") ||
		    characteristic->substr(7, 4).find_first_not_of(hex) != std::string::npos ||
		    characteristic->substr(16).find_first_not_of(hex) != std::string::npos ||
		    !key || !key->starts_with('/') || key == settings.key_file) {
			throw std::invalid_argument("invalid BLE endpoint or key");
		}
		cfg.gatt = {*settings.ble_path, *settings.ble_path + "/" + *characteristic, *key};
		return cfg;
	}
	if (!cfg.driver.tls) {
		throw std::invalid_argument("expected a TLS transport");
	}
	cfg.host = environment("NCU_CLOUD_HOST").value_or("");
	cfg.ca = environment("NCU_TLS_CA").value_or("");
	cfg.certificate = environment("NCU_TLS_CERT").value_or("");
	cfg.private_key = environment("NCU_TLS_KEY").value_or("");
	const auto port = number_option("NCU_CLOUD_PORT", 1, 65535);
	cfg.port = port ? static_cast<int>(*port) : cfg.driver.default_port;
	if (!identifier(cfg.host, true) || cfg.port < 1 || cfg.port > 65535) {
		throw std::invalid_argument("invalid cloud configuration");
	}
	cfg.reload_seconds = number_option("NCU_TLS_RELOAD_SEC", 0, 60).value_or(cfg.reload_seconds);
	if (cfg.reload_seconds && cfg.reload_seconds < 5) {
		throw std::invalid_argument("invalid TLS reload interval");
	}
	return cfg;
}

/** @brief 解析完整十进制字段并检查闭区间。
 * @param[in] name 变量名
 * @param[in] low 允许的最小值
 * @param[in] high 允许的最大值
 * @return 未设置时返回空，越界时抛出异常
 */
std::optional<unsigned> SettingsReader::number_option(const char *name, unsigned low, unsigned high)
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

/** @brief 读取非特权服务端口。
 * @param[in] name 变量名
 * @return 未设置返回零
 */
std::uint16_t SettingsReader::port_number(const char *name)
{
	return static_cast<std::uint16_t>(number_option(name, 1024, 65535).value_or(0));
}

/** @brief 校验服务端口、密钥和 VLAN 的组合。
 * @param[in] backend 启动方式
 * @return 可在服务启动时绑定的网络配置
 */
EthernetConfig SettingsReader::ethernet_config(Backend backend)
{
	const auto secret = environment("NCU_SECOC_KEY_FILE");
	const auto device = environment("NCU_VLAN_IFACE");
	const auto service = number_option("NCU_SOMEIP_SERVICE", 1, 65534);
	const auto request_id = number_option("NCU_REQUEST_DATA_ID", 1, 65534);
	const auto response_id = number_option("NCU_RESPONSE_DATA_ID", 1, 65534);
	const auto tester = number_option("NCU_DOIP_TESTER", 1, 65534);
	const auto entity = number_option("NCU_DOIP_ENTITY", 1, 65534);
	const auto ttl = number_option("NCU_SD_TTL_SEC", 1, 30);
	const auto heartbeat = number_option("NCU_SD_HEARTBEAT_MS", 100, 999);
	EthernetConfig config{
		.someip = port_number("NCU_SOMEIP_PORT"),
		.doip = port_number("NCU_DOIP_PORT"),
		.secret = secret.value_or(""),
		.sd = port_number("NCU_SD_PORT"),
		.event_group = static_cast<std::uint16_t>(number_option("NCU_SD_EVENTGROUP", 1, 65534).value_or(0)),
		.event_id = static_cast<std::uint16_t>(number_option("NCU_SD_EVENT", 32768, 65534).value_or(0)),
		.vlan = static_cast<std::uint16_t>(number_option("NCU_VLAN_ID", 1, 4094).value_or(0)),
		.interface = device.value_or("")
	};
	if ((ttl || heartbeat) && !config.event_group) {
		throw std::invalid_argument("subscription timing requires an event group");
	}
	config.max_ttl = ttl.value_or(config.max_ttl);
	config.heartbeat_ms = heartbeat.value_or(config.heartbeat_ms);
	config.request_id = static_cast<std::uint16_t>(request_id.value_or(config.request_id));
	config.response_id = static_cast<std::uint16_t>(response_id.value_or(config.response_id));
	if (request_id.has_value() != response_id.has_value() || (request_id && !config.someip) ||
	    config.request_id == config.response_id) {
		throw std::invalid_argument("invalid protection identifiers");
	}
	config.service_id = static_cast<std::uint16_t>(service.value_or(config.service_id));
	config.tester = static_cast<std::uint16_t>(tester.value_or(config.tester));
	config.entity = static_cast<std::uint16_t>(entity.value_or(config.entity));
	if ((!config.doip && (tester || entity)) || config.tester == config.entity ||
	    (!config.someip && (secret || config.sd || config.vlan || device || service)) ||
	    ((config.someip || config.doip) && backend != Backend::service) ||
	    (config.someip && (config.someip == config.doip || config.secret.empty())) ||
	    ((config.event_group || config.event_id) &&
	     (!config.event_group || !config.event_id || !config.sd || config.vlan)) ||
	    (config.vlan ? config.interface.empty() : device.has_value())) {
		throw std::invalid_argument("invalid Ethernet bench configuration");
	}
	return config;
}

/** @brief 选择后端、总线、控制端与共享监控。
 * @param[in,out] settings 按启动顺序填充的配置快照
 */
void SettingsReader::select_backend(Settings &settings)
{
	const auto mode = environment("NCU_BACKEND").value_or("replay");
	if (mode == "service") {
		settings.backend = Backend::service;
	} else if (mode == "vcan") {
		settings.backend = Backend::vcan;
	} else if (mode != "replay") {
		throw std::invalid_argument("invalid NCU_BACKEND");
	}
	const auto vcan = environment("NCU_VCAN").value_or("0");
	if ((vcan != "0" && vcan != "1") || (vcan == "1" && settings.backend == Backend::replay)) {
		throw std::invalid_argument("invalid NCU_VCAN");
	}
	settings.with_bus = settings.backend == Backend::vcan || vcan == "1";
	const auto tp = environment("NCU_ISOTP").value_or("0");
	if ((tp != "0" && tp != "1") || (tp == "1" && !settings.with_bus)) {
		throw std::invalid_argument("NCU_ISOTP=1 requires vcan");
	}
	settings.isotp = tp == "1";
	settings.monitor_enabled = number_option("NCU_MONITOR", 0, 1).value_or(0) != 0;
	if (settings.monitor_enabled && settings.backend != Backend::service) {
		throw std::invalid_argument("shared monitor requires service");
	}
	if (auto name = environment("NCU_SOCKET")) {
		settings.socket_name = *name;
	}
}

/** @brief 检查 BLE 设备与适配器。
 * @param[in,out] settings 按启动顺序填充的配置快照
 */
void SettingsReader::peripherals(Settings &settings)
{
	const auto ble = environment("NCU_BLE");
	const auto address = environment("NCU_BLE_DEVICE");
	const auto adapter = number_option("NCU_BLE_ADAPTER", 0, 255);
	const bool gatt = environment("NCU_TRANSPORT") == "ble";
	if (!NCU_WITH_BLE && (ble == "bluez" || gatt)) {
		throw std::invalid_argument("BlueZ support disabled at build time");
	}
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
}

/** @brief 检查蜂窝模块和网络配置。
 * @param[in,out] settings 按启动顺序填充的配置快照
 */
void SettingsReader::modem_config(Settings &settings)
{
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
}

/** @brief 确定记录仪分段和触发缓存限制。
 * @param[in,out] settings 按启动顺序填充的配置快照
 */
void SettingsReader::recording(Settings &settings)
{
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
}

/** @brief 校验路由、信号、日志与升级文件路径组合。
 * @param[in,out] settings 按启动顺序填充的配置快照
 */
void SettingsReader::storage(Settings &settings)
{
	settings.signals = environment.signal_files();
	settings.routes = environment("NCU_ROUTES");
	settings.route_state = environment("NCU_ROUTE_STATE");
	if (settings.route_state && (!settings.routes || settings.backend != Backend::service ||
	    settings.route_state->empty() || settings.route_state == settings.routes)) {
		throw std::invalid_argument("invalid route state path");
	}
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
}

/** @brief 装配通信、命令许可与以太网。
 * @param[in,out] settings 按启动顺序填充的配置快照
 */
void SettingsReader::sessions(Settings &settings)
{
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
}

/** @brief 配置唤醒周期、处理器、优先级和时钟观测。
 * @param[in,out] settings 按启动顺序填充的配置快照
 */
void SettingsReader::scheduling(Settings &settings)
{
	const auto tick_ms = number_option("NCU_TICK_MS", 10, 50);
	if (tick_ms) {
		settings.tick = std::chrono::milliseconds(*tick_ms);
	}
	const auto stop_ms = number_option("NCU_STOP_MS", 500, 60000);
	if (stop_ms) {
		settings.stop_budget = std::chrono::milliseconds(*stop_ms);
	}
	settings.phc = number_option("NCU_PHC", 0, 255);
	if (settings.phc && settings.backend != Backend::service) {
		throw std::invalid_argument("PHC observation requires service");
	}
	settings.cpu = number_option("NCU_CPU", 0, 1023);
	settings.rr_priority = number_option("NCU_RR_PRIORITY", 1, 99);
	if (settings.backend == Backend::replay && (tick_ms || stop_ms || settings.cpu || settings.rr_priority)) {
		throw std::invalid_argument("scheduler settings require live service");
	}
}

/** @brief 启动时一次性读取配置，空路径不得回退到模拟验签。
 * @return 覆盖整个进程生命周期的配置快照
 * @throws std::invalid_argument 后端参数或选项组合无效
 */
Settings SettingsReader::read()
{
	Settings settings;
	select_backend(settings);
	peripherals(settings);
	modem_config(settings);
	recording(settings);
	storage(settings);
	sessions(settings);
	scheduling(settings);
	environment.finish();
	return settings;
}
}

/** @brief 为当前产品创建独立的启动配置读取器。
 * @return 校验后的设置
 */
Settings read_settings()
{
	return SettingsReader{}.read();
}
}
