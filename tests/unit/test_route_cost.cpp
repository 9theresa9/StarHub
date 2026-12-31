#include "RTE/gateway.hpp"
#include <array>
#include <cassert>
#include <chrono>
#include <iostream>
#include <sstream>
#include <sys/resource.h>

namespace {
/** @brief 用相同的命中与未命中序列比较查表代价，直接索引仅存在于测试程序。
 * @param[in] table 已校验的规则表
 * @param[in] count A 通道规则数量
 */
void compare_lookup(const cp::bsw::RouteTable &table, unsigned count)
{
	std::array<const cp::bsw::Rule *, 2048> direct{};
	for (const auto &[id, rule] : table.entries('A')) {
		direct.at(id) = &rule;
	}
	for (unsigned id = 0; id < direct.size(); ++id) {
		assert(direct[id] == table.lookup('A', id));
	}
	const auto measure_ns = [count](auto lookup) {
		constexpr unsigned queries = 131072;
		unsigned hits = 0;
		const auto start = std::chrono::steady_clock::now();
		for (unsigned i = 0; i < queries; ++i) {
			const unsigned id = 0x200U + (i * 127U % 512U);
			hits += lookup(id) != nullptr ? 1U : 0U;
		}
		const auto elapsed = std::chrono::steady_clock::now() - start;
		assert(hits == (queries / 512U) * count);
		return std::chrono::duration<double, std::nano>(elapsed).count() / queries;
	};
	const auto map_ns = measure_ns([&table](unsigned id) { return table.lookup('A', id); });
	const auto direct_ns = measure_ns([&direct](unsigned id) { return direct[id]; });
	std::cout << "lookup_rules=" << count << " map_ns=" << map_ns << " direct_ns=" << direct_ns
		  << " extra_index_bytes=" << sizeof(direct) << '\n';
}

/** @brief 预热全部周期样本，单独计量推进循环，校验发送次数和过期边界。
 * @param[in] count 周期规则条数
 */
void measure(unsigned count)
{
	using namespace cp;
	constexpr Millis steps = 100000;
	std::ostringstream rules;
	rules << "BUS A a\nBUS B b\n" << std::hex;
	for (unsigned i = 0; i < count; ++i) {
		rules << "ROUTE A " << (0x200U + i) << " 0 BODY B EVERY=100 TTL=100000\n";
	}
	GatewayPath path;
	path.configure(bsw::RouteTable(rules.str()));
	compare_lookup(path.routes(), count);
	unsigned sent = 0;
	path.set_transmitter([&](const bsw::Frame &frame) {
		assert(count && frame.bus == 'B' && frame.id == 0x200U + sent % count);
		++sent;
		return true;
	});
	for (unsigned i = 0; i < count; ++i) {
		path.receive(bsw::Frame{.id = 0x200U + i}, {}, 0);
	}
	path.advance(0);
	const auto start = std::chrono::steady_clock::now();
	for (Millis now = 1; now <= steps; ++now) {
		path.advance(now);
	}
	const auto duration = std::chrono::steady_clock::now() - start;
	assert(sent == 1000U * count);
	const auto status = path.network_status();
	assert(status.find(" expired=" + std::to_string(count) + " ") != std::string::npos);
	assert(status.ends_with(count ? " scans=1001" : " scans=0"));
	rusage usage{};
	assert(getrusage(RUSAGE_SELF, &usage) == 0);
	std::cout << "rules=" << count << " steps=" << steps
		  << " mean_ns=" << std::chrono::duration<double, std::nano>(duration).count() / static_cast<double>(steps)
		  << " peak_rss_kib=" << usage.ru_maxrss << " " << status << '\n';
}
}

/** @brief CTest 覆盖三种规模，独立运行可隔离进程内存峰值。
 * @param[in] argc 参数数量
 * @param[in] argv 可选的规则条数
 * @return 参数错误返回二，否则返回零
 */
int main(int argc, char **argv)
{
	unsigned runs = 0;
	for (unsigned count : {0U, 32U, 256U}) {
		if (argc == 1 || (argc == 2 && std::to_string(count) == argv[1])) {
			measure(count);
			++runs;
		}
	}
	return runs ? 0 : 2;
}
