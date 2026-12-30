#include "BSW/Storage/nvm.hpp"
#include <charconv>
#include <stdexcept>
#include <utility>

namespace cp::bsw {
bool NvM::push(std::string text)
{
	if (pending.size() >= capacity || sequence == UINT64_MAX) {
		++dropped;
		return false;
	}
	pending.push_back({++sequence, std::move(text)});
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
	return data;
}

void NvM::restore(std::string_view data)
{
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
}
}
