#pragma once
#include "RTE/ports.hpp"
#include <systemd/sd-bus.h>

namespace cp::host {
/** @brief 每次访问前检查指定设备的配对、信任、封禁与服务解析状态。 */
struct DeviceConnection {
	sd_bus *bus = nullptr;
	DeviceConnection() = default;
	DeviceConnection(const DeviceConnection &) = delete;
	DeviceConnection &operator=(const DeviceConnection &) = delete;
	~DeviceConnection();
	PeripheralState connect(const char *path);
};
}
