#include "Platform/Linux/ble/bluez.hpp"
#include "Platform/Linux/os/thread.hpp"
#include "Platform/Linux/ble/connection.hpp"
#include "RTE/runtime.hpp"
#include <algorithm>

namespace cp::host {
namespace {
constexpr auto bluez = "org.bluez";
constexpr auto device = "org.bluez.Device1";
}

DeviceConnection::~DeviceConnection()
{
	sd_bus_flush_close_unref(bus);
}

PeripheralState DeviceConnection::connect(const char *path)
{
	if (sd_bus_open_system(&bus) < 0 || sd_bus_set_method_call_timeout(bus, 500000) < 0) {
		return {PeripheralState::error};
	}
	const auto flag = [&](const char *name) {
		int value = 0;
		return sd_bus_get_property_trivial(bus, bluez, path, device, name, nullptr, 'b', &value) < 0
			? -1 : value;
	};
	const int paired = flag("Paired");
	const int trusted = flag("Trusted");
	const int blocked = flag("Blocked");
	if (paired < 0 || trusted < 0 || blocked < 0) {
		return {PeripheralState::error};
	}
	if (!paired || !trusted || blocked) {
		return {PeripheralState::blocked};
	}
	const int connected = flag("Connected");
	if (connected == 0) {
		const auto rc = sd_bus_call_method(bus, bluez, path, device, "Connect", nullptr, nullptr, "");
		return {rc < 0 ? PeripheralState::error : PeripheralState::waiting};
	}
	if (connected < 0) {
		return {PeripheralState::error};
	}
	if (flag("ServicesResolved") != 1) {
		return {PeripheralState::waiting};
	}
	return PeripheralState::ready;
}

static PeripheralSample battery(const char *path)
{
	DeviceConnection connection;
	const auto state = connection.connect(path);
	if (state != PeripheralState::ready) {
		return {state};
	}
	std::uint8_t percent{};
	if (sd_bus_get_property_trivial(connection.bus, bluez, path, "org.bluez.Battery1", "Percentage",
	    nullptr, 'y', &percent) < 0 || percent > 100) {
		return {PeripheralState::error};
	}
	return {PeripheralState::ready, percent};
}

Bluez::Bluez(const std::string &path) : worker([this, path] {
	name_thread("sh-ble");
	while (requests.pop()) {
		replies.push(battery(path.c_str()));
	}
}) {}

Bluez::~Bluez()
{
	requests.close();
}

void Bluez::update(Runtime &rt)
{
	const auto now = rt.time_ms();
	if (!rt.awake()) {
		discard = busy;
		next = 0;
		backoff = 1000;
	}
	if (auto value = replies.try_pop()) {
		busy = false;
		if (!discard && now - sent < 5000) {
			rt.peripheral_sample(*value);
			if (value->state == PeripheralState::ready) {
				backoff = 1000;
				next = now + 5000;
			} else {
				next = now + backoff;
				backoff = std::min<Millis>(30000, backoff * 2);
			}
		}
		discard = false;
	}
	if (rt.awake() && !busy && now >= next) {
		sent = now;
		busy = requests.push(now);
	}
}
}
