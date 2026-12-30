#include "RTE/runtime.hpp"
#include "BSW/Communication/com.hpp"
#include "BSW/Diagnostics/dcm.hpp"
#include <sstream>

namespace cp {
bsw::Snapshot Runtime::snapshot() const
{
	const auto &d = vehicle.data;
	return {static_cast<std::uint16_t>(d.speed.value_or(-1)),
		static_cast<std::uint8_t>(d.soc.value_or(-1)),
		static_cast<std::uint8_t>(d.charge.value_or(-1)),
		static_cast<std::uint16_t>(d.millivolts), dem.active()};
}

void Runtime::diagnostic_ip(bsw::DoIP &session, bsw::Writer &out, bsw::View frame) const
{
	session.request(out, frame, dem, now);
}

void Runtime::status()
{
	const auto &d = vehicle.data;
	std::ostringstream row;
	row << "STATUS ms=" << now << " mode=" << int(power.mode) << " session=" << int(telematics.session)
	    << " faults=" << dem.active() << " history=" << dem.history() << " rx=" << gateway.rx
	    << " rejected=" << gateway.rejected << " unmatched=" << gateway.unmatched
	    << " bad_length=" << gateway.bad_length << " tx=" << gateway.tx << " tx_fail=" << gateway.failed
	    << " blocked=" << gateway.blocked << " collected=" << gateway.collected << " invalid=" << vehicle.invalid << " queued=" << memory.queued
	    << " depth=" << memory.pending.size() << " dropped=" << memory.dropped << " uploads=" << telematics.uploads
	    << " acked=" << telematics.acked << " timeouts=" << telematics.timeouts << " denied=" << denied
	    << " sos=" << emergency.pending << " sos_count=" << emergency.count << " update=" << int(upgrade.state)
	    << " commits=" << upgrade.commits << " aborts=" << upgrade.aborts << " gps=" << bool(d.fix)
	    << " speed=" << d.speed.value_or(-1) << " soc=" << d.soc.value_or(-1)
	    << " charge=" << d.charge.value_or(-1) << " mv=" << d.millivolts;
	output.push_back(row.str());
}

bool Runtime::signal_value(std::string_view name)
{
	if (!router.database) {
		return false;
	}
	auto row = router.database->query(name, now);
	if (row.empty()) {
		return false;
	}
	output.push_back(row);
	return true;
}

bool Runtime::query(std::string_view name)
{
	std::ostringstream row;
	if (name == "MARK") {
		return record_trigger && record_trigger(Trigger::manual, now);
	}
	if (name == "STATUS") {
		status();
		return true;
	} else if (name == "COMMANDS") {
		row << "COMMANDS policy=" << commands.name() << " last=" << memory.command_id
		    << " report_ms=" << memory.report_ms << " virtual_find=" << commands.finding()
		    << " denied=" << commands.denied;
	} else if (name == "RECORDER") {
		output.push_back(record_status ? record_status() : "RECORDER disabled");
		return true;
	} else if (name == "PERIPHERAL") {
		row << "PERIPHERAL state=" << peripheral.state() << " battery=" << peripheral.percentage() << " low=" << peripheral.low
		    << " samples=" << peripheral.samples << " failures=" << peripheral.failures;
	} else if (name == "CELL") {
		const auto access = network.radio.access;
		row << "CELL state=" << network.state() << " rat="
		    << (access == Access::nr ? "5G" : access == Access::lte ? "4G" : "NONE")
		    << " quality=" << network.radio.signal << " attempts=" << network.attempts
		    << " failures=" << network.failures << " retry_at=" << network.retry_at();
	} else if (name == "POWER") {
		row << "POWER mode=" << int(power.mode) << " acc=" << power.accessory
		    << " protected=" << power.protected_supply << " source=" << power.source
		    << " sleeps=" << power.sleeps << " wakes=" << power.wakes << " timer=" << power.timer;
	} else if (name == "ROUTES") {
		const auto policy = routing();
		row << "ROUTES awake=" << policy.awake;
		for (std::size_t i = 0; i < bsw::group_count; ++i) {
			row << " " << bsw::group_names[i] << "=" << policy.forwards(static_cast<bsw::Group>(i));
		}
	} else if (name == "BUSES") {
		row << "BUSES A=" << bus_a.label() << " B=" << bus_b.label()
		    << " off_a=" << bus_a.count() << " off_b=" << bus_b.count();
	} else if (name == "HEALTH") {
		row << "HEALTH cycles=" << watchdog.cycles << " misses=" << watchdog.misses
		    << " overdue=" << watchdog.overdue << " max_gap_ms=" << watchdog.max_gap
		    << " log_drops=" << log_drops << " tp_errors=" << tp_errors << " trace_lost=" << journal.lost();
	} else if (name == "TRACE") {
		journal.visit([&](Millis ms, Fault fault, bool active) {
			output.push_back("TRACE ms=" + std::to_string(ms) + " bit=" +
				std::to_string(static_cast<unsigned>(fault)) + " active=" + std::to_string(active));
		});
		return true;
	} else if (name == "TRIP") {
		row << "TRIP id=" << vehicle.trip << " ms=" << vehicle.elapsed
		    << " meters=" << vehicle.distance_units / 360000 << " moving=" << vehicle.data.moving
		    << " drive_ms=" << vehicle.driving_ms
		    << " idle_ms=" << vehicle.idle_ms << " max_speed=" << vehicle.max_speed
		    << " overspeeds=" << vehicle.overspeeds << " inside=" << (vehicle.inside ? int(*vehicle.inside) : -1);
	} else if (name == "DTC") {
		row << "DTC active=" << dem.active() << " history=" << dem.history();
	} else if (name == "CLEAR") {
		if (dem.clear_recovered()) {
			save_diagnostics();
		}
		return true;
	} else if (name == "SELFTEST") {
		bool ok = gateway.consistent() && bsw::valid(bsw::profile()) && memory.pending.size() <= memory.capacity &&
			  (!telematics.outstanding || (!memory.pending.empty() &&
			   memory.pending.front().seq == *telematics.outstanding && telematics.session == Session::online));
		output.emplace_back(ok ? "SELFTEST PASS" : "SELFTEST FAIL");
		return ok;
	} else {
		return false;
	}
	output.push_back(row.str());
	return true;
}

std::string Runtime::bus_diagnostic(std::string_view pdu)
{
	if (!bus_a.online() || power.mode == Mode::sleep) {
		return {};
	}
	return bus_dcm.diagnostic(pdu, dem, now);
}

void Runtime::diagnostic(std::string_view pdu)
{
	const auto reply = local_dcm.diagnostic(pdu, dem, now);
	if (!reply.empty()) {
		output.push_back("UDS " + reply);
	}
}
}
