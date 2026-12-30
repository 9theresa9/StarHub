#include "Platform/Linux/ble/bluez.hpp"
#include "RTE/runtime.hpp"
#include <algorithm>
#include <systemd/sd-bus.h>

namespace cp::host {
namespace {
constexpr auto bluez = "org.bluez";
constexpr auto device = "org.bluez.Device1";

struct Connection {
	sd_bus *bus = nullptr;
	~Connection() { sd_bus_flush_close_unref(bus); }

	BleSample read(const char *path)
	{
		if (sd_bus_open_system(&bus) < 0 || sd_bus_set_method_call_timeout(bus, 500000) < 0) {
			return {BleState::error};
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
			return {BleState::error};
		}
		if (!paired || !trusted || blocked) {
			return {BleState::blocked};
		}
		const int connected = flag("Connected");
		if (connected == 0) {
			const auto rc = sd_bus_call_method(bus, bluez, path, device, "Connect", nullptr, nullptr, "");
			return {rc < 0 ? BleState::error : BleState::waiting};
		}
		if (connected < 0) {
			return {BleState::error};
		}
		if (flag("ServicesResolved") != 1) {
			return {BleState::waiting};
		}
		std::uint8_t percent{};
		if (sd_bus_get_property_trivial(bus, bluez, path, "org.bluez.Battery1", "Percentage",
		    nullptr, 'y', &percent) < 0 || percent > 100) {
			return {BleState::error};
		}
		return {BleState::ready, percent};
	}
};
}

Bluez::Bluez(const std::string &path) : worker([this, path] {
	while (requests.pop()) {
		Connection connection;
		replies.push(connection.read(path.c_str()));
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
			rt.ble_sample(*value);
			if (value->state == BleState::ready) {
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
