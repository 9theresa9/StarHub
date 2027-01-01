#include "RTE/runtime.hpp"
#include "BSW/Communication/com.hpp"
#include "BSW/Diagnostics/dcm.hpp"
#include <sstream>
#include <utility>

namespace cp {
/** @brief 读取以太网服务快照。
 * @return 失效值使用无符号字段的全一编码
 */
bsw::Snapshot Runtime::snapshot() const
{
	const auto &d = vehicle.data;
	return {
		.speed = static_cast<std::uint16_t>(d.speed.value_or(-1)),
		.soc = static_cast<std::uint8_t>(d.soc.value_or(-1)),
		.charge = static_cast<std::uint8_t>(d.charge.value_or(-1)),
		.supply = static_cast<std::uint16_t>(d.millivolts),
		.faults = faults.diagnostics().active()
	};
}

/** @brief 将只读诊断会话与当前故障视图关联。
 * @param[in,out] connection 当前 TCP 连接的协议状态
 * @param[out] out 响应缓冲区
 * @param[in] frame 完整 DoIP 请求
 */
void Runtime::diagnostic_ip(bsw::DoIP &connection, bsw::Writer &out, bsw::View frame) const
{
	connection.request(out, frame, faults.diagnostics(), time_ms());
}

/** @brief 汇总按输入帧结算的统计，出口副本见 BUSES。
 * @return 当前事件边界的状态文本
 */
std::string Runtime::status() const
{
	const auto &gateway = path.stats();
	const auto &d = vehicle.data;
	std::ostringstream row;
	row << "STATUS ms=" << time_ms() << " mode=" << int(power.mode) << " session=" << int(session.state().session)
	    << " faults=" << faults.diagnostics().active() << " history=" << faults.diagnostics().history() << " rx=" << gateway.rx
	    << " rejected=" << gateway.rejected << " unmatched=" << gateway.unmatched
	    << " bad_length=" << gateway.bad_length << " tx=" << gateway.tx << " tx_fail=" << gateway.failed
	    << " blocked=" << gateway.blocked << " collected=" << gateway.collected << " invalid=" << vehicle.invalid << " queued=" << memory.queued
	    << " depth=" << memory.pending.size() << " dropped=" << memory.dropped << " uploads=" << session.state().uploads
	    << " acked=" << session.state().acked << " timeouts=" << session.state().timeouts << " denied=" << denied
	    << " sos=" << emergency.pending << " sos_count=" << emergency.count << " update=" << int(updates.state().state)
	    << " commits=" << updates.state().commits << " aborts=" << updates.state().aborts << " gps=" << bool(d.fix)
	    << " speed=" << d.speed.value_or(-1) << " soc=" << d.soc.value_or(-1)
	    << " charge=" << d.charge.value_or(-1) << " mv=" << d.millivolts
	    << " observed=" << gateway.observed << " decode_errors=" << gateway.decode_errors;
	return row.str();
}

/** @brief 获取采集值及其有效性。
 * @param[in] name 车型矩阵中的信号名称
 * @return 已写入查询结果时返回真
 */
bool Runtime::signal_value(std::string_view name)
{
	auto row = path.signal_value(name, time_ms());
	if (row.empty()) {
		return false;
	}
	output.push_back(std::move(row));
	return true;
}

/** @brief 在同一事件边界追加查询结果，组合快照不推进已有诊断会话的超时。
 * @param[in] name 台架查询名
 * @return 已识别并完成查询时为真
 */
bool Runtime::query(std::string_view name)
{
	if (name != "OBSERVE") {
		return read_query(name, output);
	}
	output.push_back(status());
	if (!read_query("BUSES", output)) {
		return false;
	}
	const auto &state = session.state();
	output.push_back("OUTBOX capacity=" + std::to_string(memory.capacity) +
		" peak=" + std::to_string(memory.pending_peak) +
		" in_flight=" + std::to_string(state.outstanding.has_value()) +
		" retries=" + std::to_string(state.retries()));
	// 用独立的只读查询复用 Dcm 的状态掩码和车型映射，不向外部总线发送请求。
	output.push_back("DTC_LIST " + bsw::Dcm{}.diagnostic("1902FF", faults.diagnostics(), time_ms()));
	return true;
}

/** @brief 读取单写者当前快照，不执行产品操作。
 * @param[in] name 已分词的查询名
 * @param[out] rows 按协议顺序追加响应
 * @return 已识别且自检通过时为真
 */
bool Runtime::read_query(std::string_view name, std::vector<std::string> &rows) const
{
	std::ostringstream row;
	if (name == "STATUS") {
		rows.push_back(status());
		return true;
	} else if (name == "COMMANDS") {
		row << "COMMANDS policy=" << commands.name() << " last=" << memory.command_id
		    << " report_ms=" << memory.report_ms << " virtual_find=" << commands.finding()
		    << " denied=" << commands.denied;
	} else if (name == "RECORDER") {
		rows.push_back(record_status ? record_status() : "RECORDER disabled");
		return true;
	} else if (name == "PERIPHERAL") {
		row << name << " state=" << peripheral.state() << " battery=" << peripheral.percentage() << " low=" << peripheral.low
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
		const auto policy = path.effective(power.routing());
		row << "ROUTES awake=" << policy.awake;
		for (std::size_t i = 0; i < bsw::group_count; ++i) {
			row << " " << bsw::group_names[i] << "=" << policy.forwards(static_cast<bsw::Group>(i));
		}
	} else if (name == "BUSES") {
		row << "BUSES";
		for (char bus : bsw::bus_names) {
			if (routes().contains(bus)) {
				row << " " << bus << "=" << path.controller(bus).label();
			}
		}
		for (char bus : bsw::bus_names) {
			if (routes().contains(bus)) {
				row << " off_" << static_cast<char>(bus - 'A' + 'a') << "=" << path.controller(bus).count();
			}
		}
		for (char bus : bsw::bus_names) {
			if (routes().contains(bus)) {
				const auto &port = path.stats().ports[bsw::bus_index(bus)];
				row << " sent_" << bus << "=" << port.sent << " errors_" << bus << "=" << port.errors
				    << " inhibited_" << bus << "=" << port.inhibited
				    << " usable_" << bus << "=" << (awake() && path.online(bus));
			}
		}
	} else if (name == "HEALTH") {
		row << "HEALTH cycles=" << faults.health().cycles << " misses=" << faults.health().misses
		    << " overdue=" << faults.health().overdue << " max_gap_ms=" << faults.health().max_gap
		    << " log_drops=" << log_drops << " tp_errors=" << tp_errors << " trace_lost=" << faults.trace().lost();
	} else if (name == "TRACE") {
		faults.trace().visit([&](Millis ms, Fault fault, bool active) {
			rows.push_back("TRACE ms=" + std::to_string(ms) + " bit=" +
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
		row << "DTC active=" << faults.diagnostics().active() << " history=" << faults.diagnostics().history();
	} else if (name == "SELFTEST") {
		bool ok = path.stats().consistent() && bsw::valid(bsw::profile()) && memory.pending.size() <= memory.capacity &&
			  (!session.state().outstanding || (!memory.pending.empty() &&
			   memory.pending.front().seq == *session.state().outstanding && session.state().session == Session::online));
		rows.emplace_back(ok ? "SELFTEST PASS" : "SELFTEST FAIL");
		return ok;
	} else {
		return false;
	}
	rows.push_back(row.str());
	return true;
}

/** @brief 在配置的本地通道上分发内核已重组的诊断请求。
 * @param[in] pdu 十六进制 UDS 数据
 * @return 休眠、离线或无需响应时返回空串
 */
std::string Runtime::bus_diagnostic(std::string_view pdu)
{
	if (!permits_diagnostics(routes().isotp().bus)) {
		return {};
	}
	return bus_dcm.diagnostic(pdu, faults.diagnostics(), time_ms());
}

/** @brief 处理本机独立诊断会话。
 * @param[in] pdu 十六进制 UDS 请求
 */
void Runtime::diagnostic(std::string_view pdu)
{
	const auto reply = local_dcm.diagnostic(pdu, faults.diagnostics(), time_ms());
	if (!reply.empty()) {
		output.push_back("UDS " + reply);
	}
}
}
