#include "BSW/Communication/routes.hpp"
#include <algorithm>
#include <charconv>
#include <sstream>
#include <set>
#include <stdexcept>

namespace cp::bsw {
/** @brief 将逻辑名称限制在已声明的 A 到 H 之间。
 * @param[in] bus 通道字母
 * @return 通道存在时返回真
 */
bool RouteTable::contains(char bus) const
{
	return bus_index(bus) < names.size() && !device(bus).empty();
}

/** @brief 判定是否为接收端，纯发送端仍须监听总线错误。
 * @param[in] bus 逻辑通道
 * @return 有采集或路由任务时返回真
 */
bool RouteTable::ingress(char bus) const
{
	return contains(bus) && (collects(bus) || channel(bus).nm.cycle || !rules.at(bus_index(bus)).empty());
}

/** @brief 精确匹配源通道和标准帧标识符。
 * @param[in] bus 逻辑通道
 * @param[in] id 帧标识符
 * @return 未授权时返回空指针
 */
const Rule *RouteTable::lookup(char bus, unsigned id) const
{
	if (!contains(bus)) {
		return nullptr;
	}
	const auto &list = rules.at(bus_index(bus));
	const auto it = list.find(id);
	return it == list.end() ? nullptr : &it->second;
}

/** @brief 整份策略必须通过校验，禁止跳过错误行。
 * @param[in] ok 校验结论
 */
static void require(bool ok)
{
	if (!ok) {
		throw std::invalid_argument("invalid gateway policy");
	}
}

/** @brief 读取有上界的非负整数，不接受部分转换。
 * @param[in] token 无符号文本
 * @param[in] limit 上界
 * @param[in] radix 进制
 * @return 校验后的值
 */
static unsigned number(std::string_view token, unsigned limit, int radix = 10)
{
	unsigned value = 0;
	const auto end = token.data() + token.size();
	const auto parsed = std::from_chars(token.data(), end, value, radix);
	require(parsed.ec == std::errc{} && parsed.ptr == end && value <= limit);
	return value;
}

/** @brief 解析三位标准标识符。
 * @param[in] token 十六进制字符串
 * @return 帧标识符
 */
static unsigned identifier(std::string_view token)
{
	require(token.size() == 3);
	return number(token, 2047, 16);
}

/** @brief 解析显式帧格式。
 * @param[in] token 格式名称
 * @return 经典帧、普通 FD 或加速 FD
 */
static Format format(std::string_view token)
{
	require(token == "CAN" || token == "FD" || token == "BRS");
	return token == "CAN" ? Format::classic : token == "FD" ? Format::fd : Format::brs;
}

/** @brief 解析位段复制参数，后续结合输入输出长度检查边界。
 * @param[in] text 起点、位宽、目标偏移和目标长度
 * @return 位映射
 */
static Mapping mapping(std::string_view text)
{
	Mapping bits;
	for (auto *part : {&bits.start, &bits.width, &bits.offset}) {
		const auto split = text.find(',');
		require(split != text.npos);
		*part = number(text.substr(0, split), 512);
		text.remove_prefix(split + 1);
	}
	bits.length = number(text, 64);
	require(bits.width > 0 && bits.offset + bits.width <= 8 * bits.length);
	return bits;
}

/** @brief 解析单条许可的附加限制，拒绝重复和未知选项。
 * @param[in,out] row 剩余参数
 * @param[in,out] rule 尚未发布的规则
 */
static void options(std::istringstream &row, Rule &rule)
{
	std::set<std::string> seen;
	std::string arg;
	while (row >> arg) {
		const auto pos = arg.find('=');
		const auto key = arg.substr(0, pos);
		require(pos != arg.npos && seen.insert(key).second);
		const auto value = arg.substr(pos + 1);
		if (key == "TO") {
			rule.target_id = identifier(value);
		} else if (key == "IN") {
			rule.input = format(value);
		} else if (key == "OUT") {
			rule.output = format(value);
		} else if (key == "BITS") {
			rule.bits = mapping(value);
		} else {
			const auto ms = number(value, 3600000);
			require(ms && (key == "MIN" || key == "EVERY" || key == "TTL"));
			if (key == "MIN") {
				rule.minimum = ms;
			} else if (key == "EVERY") {
				rule.period = ms;
			} else {
				rule.lifetime = ms;
			}
		}
	}
	if (!seen.contains("OUT")) {
		rule.output = rule.input;
	}
	require(valid_length(rule.input, rule.length) && rule.bits.start + rule.bits.width <= 8 * rule.length);
	require(valid_length(rule.output, rule.bits.width ? rule.bits.length : rule.length));
	require(rule.period ? rule.lifetime > rule.period && rule.minimum <= rule.period : !rule.lifetime);
}

/** @brief 插入唯一的源通道和标识符组合。
 * @param[in] source 接收通道
 * @param[in] id 输入标识符
 * @param[in] rule 已解析的许可
 */
void RouteTable::add(char source, unsigned id, const Rule &rule)
{
	auto copy = rule;
	++count;
	if (!copy.period && copy.minimum) {
		copy.slot = limits++;
	}
	require(contains(source) && count <= rule_limit && rules.at(bus_index(source)).emplace(id, copy).second);
}

/** @brief 查看虚拟诊断链路是否独占此标识符。
 * @param[in] bus 逻辑通道
 * @param[in] id 帧标识符
 * @return 任一请求或响应匹配时为真
 */
bool RouteTable::diagnostic_id(char bus, unsigned id) const
{
	return std::any_of(links.begin(), links.end(), [bus, id](const auto &link) { return link.owns(bus, id); });
}

/** @brief 检查输入、改写后的输出和管理通道是否占用指定地址。
 * @param[in] bus 通道
 * @param[in] id 待保留的标识符
 * @return 已占用时为真
 */
bool RouteTable::reserved(char bus, unsigned id) const
{
	if (!contains(bus) || lookup(bus, id) || (channel(bus).nm.cycle && channel(bus).nm.id == id) ||
	    diagnostic_id(bus, id)) {
		return true;
	}
	for (const auto &list : rules) {
		for (const auto &entry : list) {
			if (entry.second.targets(bus) && entry.second.target_id == id) {
				return true;
			}
		}
	}
	return false;
}

/** @brief 启动和重载共用同一套本地诊断地址冲突检查。
 * @return 接线支持 ISO-TP 且两个标识符均可独占时为真
 */
bool RouteTable::allows_isotp() const
{
	return contains(local.bus) && channel(local.bus).medium == Medium::can && !channel(local.bus).listen &&
		local.request != local.response && !reserved(local.bus, local.request) && !reserved(local.bus, local.response);
}

/** @brief 保留已绑定的资源与接收过滤器，禁止同版本和回退。
 * @param[in] other 已校验的候选表
 * @return 可在事件线程替换时为真
 */
bool RouteTable::compatible(const RouteTable &other) const
{
	for (char bus : bus_names) {
		if (ingress(bus) != other.ingress(bus)) {
			return false;
		}
	}
	return other.revision > revision && names == other.names && channels == other.channels &&
		collectors == other.collectors && links == other.links && local == other.local;
}

/** @brief 按通道和改写后的标识符进行三色遍历，忽略功能组及长度差异。 */
void RouteTable::validate() const
{
	std::map<std::pair<char, unsigned>, int> colors;
	const auto allowed = [&](char bus, unsigned id) {
		const auto &nm = channel(bus).nm;
		return (!nm.cycle || id != nm.id) && !diagnostic_id(bus, id);
	};
	const auto visit = [&](auto &self, char bus, unsigned id) -> void {
		auto &color = colors[{bus, id}];
		require(color != 1 && allowed(bus, id));
		const auto *rule = lookup(bus, id);
		if (!rule || color == 2) {
			return;
		}
		color = 1;
		require(rule->input == Format::classic || channel(bus).fd);
		for (const auto target : rule->destinations()) {
			require(bus != target && !channel(target).listen &&
				(rule->output == Format::classic || channel(target).fd));
			self(self, target, rule->target_id);
		}
		color = 2;
	};
	for (char bus : bus_names) {
		for (const auto &entry : entries(bus)) {
			visit(visit, bus, entry.first);
		}
	}
	for (const auto &diagnostic : links) {
		const auto &port = channel(diagnostic.bus);
		require(port.medium == Medium::can && !port.listen && !port.nm.cycle);
	}
}

/** @brief 在装配或重载时解析源通道的帧名，按通道配置时不得借用其他目录。
 * @param[in] catalog 已校验的车型报文目录
 * @param[in] bus 规则的输入通道
 * @param[in] name 不含前缀的报文名
 * @return 当前规则固定的标准帧标识符与字节数
 */
static FrameSpec resolve_frame(const FrameCatalog &catalog, char bus, const std::string &name)
{
	const auto source = catalog.find(catalog.contains(0) ? char{} : bus);
	require(source != catalog.end() && (!catalog.contains(0) || catalog.size() == 1));
	const auto frame = source->second.find(name);
	if (frame == source->second.end() || frame->second.id > 2047 || frame->second.length > 8) {
		throw std::invalid_argument("unknown or invalid DBC frame in gateway policy");
	}
	return frame->second;
}

/** @brief 解析完整配置，沿用未声明版本的经典 CAN 台架格式。
 * @param[in] config 最多 64 KiB 的配置文本
 * @param[in] catalog 可选的标准帧目录，只在解析命名白名单时读取
 * @throws std::invalid_argument 任一条声明无效则拒绝整份配置
 */
RouteTable::RouteTable(std::string_view config, const FrameCatalog &catalog)
{
	require(config.size() <= 65536 && config.find('\0') == config.npos);
	std::istringstream input{std::string(config)};
	std::string line;
	std::set<unsigned> ports;
	Destinations rates{};
	bool declared = false, explicit_tp = false;
	while (std::getline(input, line)) {
		std::istringstream row(line);
		std::string op, source, value, extra;
		if (!(row >> op)) {
			continue;
		}
		require(bool(row >> source));
		if (op == "VERSION") {
			require(!revision && !(row >> extra));
			revision = number(source, UINT32_MAX);
			require(revision > 0);
			continue;
		}
		require(source.size() == 1 && bus_index(source[0]) < bus_limit);
		const char bus = source[0];
		const auto index = bus_index(bus);
		auto &port = channels[index];
		if ((op == "BUS" || op == "PORT") && !contains(bus)) {
			if (op == "PORT") {
				require(bool(row >> port.driver) && port.driver.size() <= 32 &&
					port.driver.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_-") == port.driver.npos &&
					port.driver != "socketcan" && port.driver != "udp");
				port.medium = Medium::external;
			}
			require(bool(row >> value) && value.size() < 16 &&
				value.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-") == value.npos &&
				std::find(names.begin(), names.end(), value) == names.end());
			names[index] = value;
			if (row >> extra) {
				require(extra == "FD" || extra == "RX" || extra == "RXFD");
				port.listen = extra != "FD";
				port.fd = extra != "RX";
			}
			declared = true;
		} else if (op == "UDP" && !contains(bus)) {
			std::string peer, codec;
			require(bool(row >> value >> peer >> codec) && (codec == "RAW" || codec == "SOMEIP"));
			port.local = number(value, 65535);
			port.peer = number(peer, 65535);
			require(port.local >= 1024 && port.peer >= 1024 &&
				ports.insert(port.local).second && ports.insert(port.peer).second);
			port.medium = codec == "RAW" ? Medium::udp : Medium::someip;
			port.driver = "udp";
			std::string service, event;
			if (row >> service) {
				require(port.medium == Medium::someip && bool(row >> event));
				port.notification = {number(service, 65534, 16), number(event, 65534, 16)};
				require(port.notification.service && port.notification.event >= 0x8000);
			}
			port.fd = true;
			names[index] = "udp:" + value;
			declared = true;
		} else if (!contains(bus)) {
			throw std::invalid_argument("undeclared bus");
		} else if (op == "COLLECT" && !collectors[index]) {
			collectors[index] = true;
		} else if (op == "RATE" && !rates[index] && port.medium == Medium::can) {
			std::string rate;
			require(bool(row >> value >> rate));
			port.arbitration = number(value, 1000000);
			port.data_rate = number(rate, 12000000);
			require(port.arbitration && port.data_rate >= port.arbitration);
			rates[index] = true;
		} else if (op == "NM" && !port.nm.cycle && !port.listen) {
			std::string node, cycle, timeout, wait;
			require(bool(row >> value >> node >> cycle >> timeout >> wait));
			port.nm = {identifier(value), number(node, 255), number(cycle, 60000),
				number(timeout, 60000), number(wait, 60000)};
			require(port.nm.cycle && port.nm.cycle < port.nm.timeout && port.nm.wait);
		} else if (op == "ISOTP" && !explicit_tp) {
			std::string response;
			require(bool(row >> value >> response));
			local = {bus, identifier(value), identifier(response)};
			explicit_tp = true;
		} else if ((op == "DIAG" || op == "TARGET") && links.size() < diagnostic_limit) {
			std::string tx, rx, tcp;
			require(bool(row >> value >> tx >> rx >> tcp));
			DiagnosticLink diagnostic{bus, number(value, 65535, 16), identifier(tx), identifier(rx), number(tcp, 65535)};
			if (op == "TARGET") {
				const auto root = std::find_if(links.begin(), links.end(), [&](const auto &link) {
					return !link.additional && link.port == diagnostic.port && link.bus == bus;
				});
				require(root != links.end());
				diagnostic.tester = root->tester;
				diagnostic.additional = true;
			} else if (row >> extra) {
				diagnostic.tester = number(extra, 65534, 16);
			}
			require(diagnostic.address && diagnostic.tester && diagnostic.address != diagnostic.tester &&
				diagnostic.port >= 1024 &&
				diagnostic.request != diagnostic.response &&
				!diagnostic_id(bus, diagnostic.request) && !diagnostic_id(bus, diagnostic.response));
			for (const auto &existing : links) {
				require(existing.address != diagnostic.address && (diagnostic.additional || existing.port != diagnostic.port) &&
					existing.address != diagnostic.tester && existing.tester != diagnostic.address);
			}
			links.push_back(diagnostic);
		} else if (op == "ROUTE") {
			std::string group, targets;
			require(bool(row >> value));
			const bool named = value.front() == '@';
			FrameSpec frame{};
			if (named) {
				frame = resolve_frame(catalog, bus, value.substr(1));
			} else {
				std::string dlc;
				require(bool(row >> dlc) && (dlc.size() == 1 || dlc.front() != '0'));
				frame = {identifier(value), number(dlc, 64)};
			}
			require(bool(row >> group >> targets));
			const auto match = std::find(group_names.begin(), group_names.end(), group);
			require(match != group_names.end());
			Rule rule{frame.length, static_cast<Group>(match - group_names.begin())};
			rule.target_id = frame.id;
			// 只收录已声明目标，维持字母顺序。数量不符即有重复或未知目标。
			for (const char target : bus_names) {
				if (contains(target) && targets.find(target) != targets.npos) {
					rule.outlets[rule.outlet_count++] = target;
				}
			}
			require(rule.outlet_count == targets.size());
			options(row, rule);
			require(!named || rule.input == Format::classic);
			add(bus, frame.id, rule);
		} else {
			throw std::invalid_argument("invalid gateway declaration");
		}
		require(!(row >> extra));
	}
	require(declared);
	// 同一截止时间沿用通道及报文标识升序，避免配置行顺序改变发送顺序。
	for (auto &channel_rules : rules) {
		for (auto &entry : channel_rules) {
			if (entry.second.period) {
				entry.second.slot = periods++;
			}
		}
	}
	validate();
	require(!explicit_tp || allows_isotp());
}
}
