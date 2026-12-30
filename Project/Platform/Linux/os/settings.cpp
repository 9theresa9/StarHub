#include "Platform/Linux/os/settings.hpp"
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
	if (auto name = environment("NCU_SOCKET")) {
		settings.socket_name = *name;
	}
	settings.outbox = environment("NCU_OUTBOX");
	settings.key_file = environment("NCU_KEY_FILE");
	const auto image = environment("NCU_IMAGE");
	const auto signature = environment("NCU_SIGNATURE");
	const auto key = environment("NCU_OTA_PUBKEY");
	if (image || signature || key) {
		settings.firmware = ImageFiles{image.value_or(""), signature.value_or(""), key.value_or("")};
	}
	return settings;
}
}
