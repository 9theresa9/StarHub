#include "Platform/Linux/modem/manager.hpp"
#include "Platform/Linux/os/thread.hpp"
#include "RTE/runtime.hpp"
#include <memory>
#include <stdexcept>
#include <systemd/sd-bus.h>

namespace cp::host {
namespace {
constexpr auto nm = "org.freedesktop.NetworkManager";
constexpr auto root = "/org/freedesktop/NetworkManager";
constexpr auto device = "org.freedesktop.NetworkManager.Device";
constexpr auto connection = "org.freedesktop.NetworkManager.Connection.Active";
constexpr auto mm = "org.freedesktop.ModemManager1";
constexpr auto modem = "org.freedesktop.ModemManager1.Modem";

void checked(int rc)
{
	if (rc < 0) {
		throw std::runtime_error("modem D-Bus operation failed");
	}
}

struct Reply {
	sd_bus_message *data = nullptr;
	~Reply() { sd_bus_message_unref(data); }
	std::string text(const char *type)
	{
		const char *result = nullptr;
		if (sd_bus_message_read(data, type, &result) <= 0 || !result) {
			throw std::runtime_error("missing modem property");
		}
		return result;
	}
};

/** @brief 只操作指定设备与 UUID，既有连接由原管理者持有，不接管其他承载。 */
class SessionBus {
	sd_bus *bus = nullptr;
	const ModemConfig &config;
	std::string owned;

	std::string property(const char *service, const std::string &path, const char *api,
		const char *name, const char *type)
	{
		Reply reply;
		checked(sd_bus_get_property(bus, service, path.c_str(), api, name, nullptr, &reply.data, type));
		return reply.text(type);
	}

	template<class T>
	T number(const char *service, const std::string &path, const char *api, const char *name, char type)
	{
		T result{};
		checked(sd_bus_get_property_trivial(bus, service, path.c_str(), api, name, nullptr, type, &result));
		return result;
	}
public:
	explicit SessionBus(const ModemConfig &cfg) : config(cfg) {}
	~SessionBus() { sd_bus_unref(bus); }

	Radio poll(bool awake, bool activate)
	{
		if (!bus || sd_bus_is_open(bus) <= 0) {
			bus = sd_bus_unref(bus);
			checked(sd_bus_open_system(&bus));
			checked(sd_bus_set_method_call_timeout(bus, 1000000));
		}
		Reply lookup;
		checked(sd_bus_call_method(bus, nm, root, nm, "GetDeviceByIpIface", nullptr, &lookup.data,
			"s", config.interface.c_str()));
		const auto path = lookup.text("o");
		if (number<unsigned>(nm, path, device, "DeviceType", 'u') != 8) {
			return {Access::occupied};
		}
		const auto active = property(nm, path, device, "ActiveConnection", "o");
		if (active != owned) {
			owned.clear();
		}
		if (active != "/" && property(nm, active, connection, "Uuid", "s") != config.uuid) {
			owned.clear();
			return {Access::occupied};
		}
		if (!awake) {
			if (!owned.empty()) {
				checked(sd_bus_call_method(bus, nm, root, nm, "DeactivateConnection", nullptr, nullptr,
					"o", owned.c_str()));
				owned.clear();
			}
			return {};
		}
		const auto udi = property(nm, path, device, "Udi", "s");
		if (!udi.starts_with("/org/freedesktop/ModemManager1/Modem/")) {
			return {};
		}
		const auto state = number<int>(mm, udi, modem, "State", 'i');
		if (state == 2) {
			return {Access::locked};
		}
		if (property(mm, udi, modem, "Sim", "o") == "/") {
			return {Access::absent};
		}
		const auto tech = number<unsigned>(mm, udi, modem, "AccessTechnologies", 'u');
		if (state < 8 || !(tech & 0xc000U)) {
			return {Access::searching};
		}
		Radio report{(tech & 0x8000U) ? Access::nr : Access::lte};
		Reply strength;
		checked(sd_bus_get_property(bus, mm, udi.c_str(), modem, "SignalQuality", nullptr, &strength.data, "(ub)"));
		unsigned pct = 0;
		int recent = 0;
		checked(sd_bus_message_read(strength.data, "(ub)", &pct, &recent));
		report.signal = recent && pct <= 100 ? static_cast<int>(pct) : -1;
		if (active != "/") {
			report.bearer = number<unsigned>(nm, active, connection, "State", 'u') == 2;
		} else if (activate && (report.signal < 0 || report.signal >= 15)) {
			Reply profile, result;
			checked(sd_bus_call_method(bus, nm, "/org/freedesktop/NetworkManager/Settings",
				"org.freedesktop.NetworkManager.Settings", "GetConnectionByUuid", nullptr, &profile.data,
				"s", config.uuid.c_str()));
			const auto target = profile.text("o");
			if (sd_bus_call_method(bus, nm, root, nm, "ActivateConnection", nullptr, &result.data, "ooo",
			    target.c_str(), path.c_str(), "/") < 0) {
				report.failed = true;
			} else {
				owned = result.text("o");
			}
		}
		return report;
	}
};
}

Manager::Manager(const ModemConfig &config) : worker([this, config] {
	name_thread("sh-modem");
	SessionBus session(config);
	while (auto request = requests.pop()) {
		try {
			results.push(session.poll(request->awake, request->activate));
		} catch (const std::runtime_error &) {
			results.push({});
		}
	}
	try {
		session.poll(false, false);
	} catch (const std::runtime_error &) {
		// 退出时不强制断开归属无法核实的连接。
	}
})
{
}

Manager::~Manager()
{
	requests.close();
}

void Manager::update(Runtime &rt)
{
	if (const auto report = results.try_pop()) {
		busy = false;
		if (awake && rt.awake()) {
			rt.radio(*report);
		}
	}
	const bool activate = rt.dialing() && rt.dial_attempts() != last_attempt;
	if (busy || (awake == rt.awake() && (!awake || (!activate && rt.time_ms() < next)))) {
		return;
	}
	awake = rt.awake();
	busy = requests.push({awake, awake && activate});
	if (busy) {
		last_attempt = rt.dial_attempts();
		next = rt.time_ms() + 1000;
	}
}
}
