#include "BSW/Storage/nvm.hpp"
#include <algorithm>
#include <charconv>
#include <stdexcept>
#include <utility>

namespace cp::bsw {
/** @brief 将新记录追加到待发队列，满载时保留原队列和峰值。
 * @param[in] text 待上传记录，成功后由队列持有
 * @return 分配序号并入队成功时为真
 */
bool NvM::push(std::string text)
{
	if (pending.size() >= capacity || sequence == UINT64_MAX) {
		++dropped;
		return false;
	}
	pending.push_back({++sequence, std::move(text)});
	pending_peak = std::max(pending_peak, pending.size());
	++queued;
	changed = true;
	return true;
}

void NvM::pop()
{
	pending.pop_front();
	changed = true;
}

std::string NvM::encode() const
{
	std::string data = "DM1 " + std::to_string(diagnostics.size()) + "\n" + diagnostics;
	data += std::to_string(sequence) + "\n";
	for (const auto &record : pending) {
		data += record.text + "\n";
	}
	if (command_id) {
		data = "CMD1 " + std::to_string(command_id) + " " + std::to_string(report_ms) +
			" " + command_result + "\n" + data;
	}
	return data;
}

/** @brief 可选的命令处理进度与队列一起原子提交，兼容历史 DM1 快照。 */
static void restore_commands(NvM &state, std::string_view &data)
{
	if (!data.starts_with("CMD1 ")) {
		return;
	}
	data.remove_prefix(5);
	auto number = [&](auto &value) {
		const auto end = data.find(' ');
		if (end == data.npos) {
			throw std::runtime_error("missing command metadata");
		}
		const auto result = std::from_chars(data.data(), data.data() + end, value);
		if (result.ec != std::errc{} || result.ptr != data.data() + end) {
			throw std::runtime_error("invalid command metadata");
		}
		data.remove_prefix(end + 1);
	};
	number(state.command_id);
	number(state.report_ms);
	const auto end = data.find('\n');
	if (!state.command_id || state.report_ms < 1000 || state.report_ms > 60000 ||
	    end == 0 || end > 192 || !data.substr(end + 1).starts_with("DM1 ")) {
		throw std::runtime_error("invalid command state");
	}
	state.command_result = data.substr(0, end);
	for (const char ch : state.command_result) {
		if (ch < ' ' || ch > '~') {
			throw std::runtime_error("invalid command result");
		}
	}
	data.remove_prefix(end + 1);
}

/** @brief 启动期从完整快照恢复积压，不跨重启继承历史峰值。
 * @param[in] data 已解封的队列快照
 * @throws std::runtime_error 数据非法时中止启动并弃用候选对象
 */
void NvM::restore(std::string_view data)
{
	restore_commands(*this, data);
	// 兼容只有队列的早期快照，其首行是十进制末序号。
	if (data.starts_with("DM1 ")) {
		data.remove_prefix(4);
		const auto header_end = data.find('\n');
		if (!header_end || header_end == data.npos) {
			throw std::runtime_error("invalid diagnostic block header");
		}
		std::size_t length = 0;
		auto [ptr, error] = std::from_chars(data.data(), data.data() + header_end, length);
		if (error != std::errc{} || ptr != data.data() + header_end || length > 1024 ||
		    length >= data.size() - header_end - 1) {
			throw std::runtime_error("invalid diagnostic block length");
		}
		data.remove_prefix(header_end + 1);
		diagnostics = data.substr(0, length);
		data.remove_prefix(length);
	}
	const auto end = data.find('\n');
	if (end == data.npos || data.back() != '\n') {
		throw std::runtime_error("bad NvM block");
	}
	auto [pos, ec] = std::from_chars(data.data(), data.data() + end, sequence);
	if (ec != std::errc{} || pos != data.data() + end) {
		throw std::runtime_error("bad sequence");
	}
	data.remove_prefix(end + 1);
	while (!data.empty()) {
		const auto length = data.find('\n');
		if (length == 0 || length > 512 || pending.size() >= capacity || pending.size() >= sequence) {
			throw std::runtime_error("bad NvM record");
		}
		pending.push_back({0, std::string(data.substr(0, length))});
		data.remove_prefix(length + 1);
	}
	auto first = sequence - pending.size();
	for (auto &record : pending) {
		record.seq = ++first;
	}
	pending_peak = pending.size();
}
}
