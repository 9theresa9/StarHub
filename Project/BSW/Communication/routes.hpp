#pragma once
#include "BSW/Communication/types.hpp"
#include "BSW/Communication/catalog.hpp"
#include <string>
#include <vector>

namespace cp::bsw {
using Destinations = std::array<bool, bus_limit>;
inline constexpr std::size_t rule_limit = 256;

/** @brief 将通道名映射为固定数组下标。
 * @param[in] bus 待检查的通道字母
 * @return A 至 H 对应 0 至 7，其他字符返回越界值，调用方须检查
 */
constexpr std::size_t bus_index(char bus)
{
	return static_cast<std::size_t>(bus - 'A');
}

/** @brief 根据 RTE 帧契约中的容量生成逻辑通道。
 * @return 从 A 开始按下标递增的通道名表
 */
constexpr std::array<char, bus_limit> make_bus_names()
{
	static_assert(bus_limit > 0 && bus_limit <= 26);
	std::array<char, bus_limit> names{};
	for (std::size_t i = 0; i < names.size(); ++i) {
		names[i] = static_cast<char>('A' + i);
	}
	return names;
}

inline constexpr auto bus_names = make_bus_names();

enum class Medium { can, udp, someip, external };

struct Notification {
	unsigned service = 0x5101, event = 0x8001;
	bool operator==(const Notification &) const = default;
};

struct LocalDiagnostic {
	char bus = 'A';
	unsigned request = 0x7e0, response = 0x7e8;
	bool operator==(const LocalDiagnostic &) const = default;
};

struct NetworkTiming {
	unsigned id = 0, node = 0;
	Millis cycle = 0, timeout = 0, wait = 0;
	bool operator==(const NetworkTiming &) const = default;
};

struct Channel {
	Medium medium = Medium::can;
	bool fd = false, listen = false;
	unsigned local = 0, peer = 0;
	unsigned arbitration = 500000, data_rate = 2000000;
	NetworkTiming nm{};
	Notification notification{};
	std::string driver = "socketcan"; ///< 启动期查找已注册驱动，不加载外部文件
	bool operator==(const Channel &) const = default;
};

inline constexpr std::size_t diagnostic_limit = 8;

struct DiagnosticLink {
	char bus = 0;
	unsigned address = 0, request = 0, response = 0, port = 0, tester = 0x0e00;
	bool additional = false; ///< 与已声明的同总线监听器共享一个 TCP 会话
	bool owns(char channel, unsigned id) const
	{
		return bus == channel && (id == request || id == response);
	}
	bool operator==(const DiagnosticLink &) const = default;
};

struct Mapping {
	unsigned start = 0, width = 0, offset = 0, length = 0;
};

struct Rule {
	unsigned length;
	Group group;
	Format input = Format::classic;
	Format output = Format::classic;
	unsigned target_id = 0, slot = 0;
	Millis minimum = 0, period = 0, lifetime = 0;
	Mapping bits{}; ///< 只复制授权位段，目标帧其余位清零
	std::array<char, bus_limit> outlets{};
	std::size_t outlet_count = 0;
	bool targets(char bus) const
	{
		for (const auto target : destinations()) {
			if (target == bus) {
				return true;
			}
		}
		return false;
	}
	std::span<const char> destinations() const { return std::span(outlets).first(outlet_count); }
};

/** @brief 启动期校验全部路径，运行期只允许只读查表。 */
class RouteTable {
	std::array<std::string, bus_limit> names{};
	std::array<std::map<unsigned, Rule>, bus_limit> rules{};
	Destinations collectors{}; ///< 无采集源时不更新车辆状态
	void add(char source, unsigned id, const Rule &rule);
	std::array<Channel, bus_limit> channels{};
	std::vector<DiagnosticLink> links;
	LocalDiagnostic local{};
	unsigned revision = 0;
	unsigned count = 0, periods = 0, limits = 0;
	void validate() const;
public:
	explicit RouteTable(bool synthetic = true);
	explicit RouteTable(std::string_view config, const FrameCatalog &catalog = {});
	RouteTable(const char *config) : RouteTable(std::string_view(config)) {}
	unsigned period_count() const { return periods; }
	unsigned limit_count() const { return limits; }
	unsigned version() const { return revision; }
	const Channel &channel(char bus) const { return channels.at(bus_index(bus)); }
	const auto &diagnostics() const { return links; }
	bool diagnostic_id(char bus, unsigned id) const;
	const LocalDiagnostic &isotp() const { return local; }
	bool allows_isotp() const;
	bool compatible(const RouteTable &other) const;
	bool reserved(char bus, unsigned id) const;
	bool contains(char bus) const;
	bool ingress(char bus) const;
	bool collects(char bus) const { return contains(bus) && collectors[bus_index(bus)]; }
	const std::string &device(char bus) const { return names.at(bus_index(bus)); }
	const auto &entries(char bus) const { return rules.at(bus_index(bus)); }
	const Rule *lookup(char bus, unsigned id) const;
};
}
