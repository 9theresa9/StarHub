#include "Platform/Linux/os/profile.hpp"
#include "Platform/Linux/storage/files.hpp"
#include "RTE/ports.hpp"
#include <cstdlib>
#include <sstream>
#include <stdexcept>

namespace cp::host {
/** @brief 读取有界的键值文件，不解释命令、引号或变量。
 * @throws std::invalid_argument 文件语法、重复键或环境覆盖不符合约束
 */
Profile::Profile()
{
	const auto *path = std::getenv("NCU_PROFILE");
	if (!path) {
		return;
	}
	const auto data = load_file(path, 65536);
	if (data.find('\0') != std::string::npos) {
		throw std::invalid_argument("NUL in NCU_PROFILE");
	}
	std::istringstream input(data);
	std::string row;
	while (std::getline(input, row)) {
		if (row.ends_with('\r')) {
			row.pop_back();
		}
		if (row.empty() || row.front() == '#') {
			continue;
		}
		const auto split = row.find('=');
		const auto name = row.substr(0, split);
		if (split == row.npos || split + 1 == row.size() || !name.starts_with("NCU_") ||
		    name.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_") != name.npos ||
		    row.find_first_of("\r\t") != row.npos || row[split + 1] == ' ' || row.back() == ' ' ||
		    std::getenv(name.c_str()) || !fields.emplace(name, Field{row.substr(split + 1)}).second) {
			throw std::invalid_argument("invalid or conflicting NCU_PROFILE entry");
		}
	}
	if (fields.empty() || !input.eof()) {
		throw std::invalid_argument("empty or unreadable NCU_PROFILE");
	}
}

/** @brief 保留显式空环境变量，交由对应产品验证。
 * @param[in] name 配置键
 * @return 文件值、环境值或未设置
 */
std::optional<std::string> Profile::operator()(const char *name)
{
	if (auto it = fields.find(name); it != fields.end()) {
		it->second.used = true;
		return it->second.value;
	}
	if (const auto *value = std::getenv(name)) {
		return std::string(value);
	}
	return std::nullopt;
}

/** @brief 同时支持传统单矩阵和按通道绑定的矩阵，禁止两种来源混用。
 * @return 逻辑通道到文件路径的有界映射，零代表自动选择唯一采集源
 */
std::map<char, std::string> Profile::signal_files()
{
	std::map<char, std::string> files;
	if (auto single = (*this)("NCU_SIGNALS")) {
		files.emplace(0, std::move(*single));
	}
	for (std::size_t i = 0; i < bus_limit; ++i) {
		const auto bus = static_cast<char>('A' + i);
		const auto key = std::string("NCU_SIGNALS_") + bus;
		if (auto path = (*this)(key.c_str())) {
			if (files.contains(0)) {
				throw std::invalid_argument("ambiguous signal sources");
			}
			files.emplace(bus, std::move(*path));
		}
	}
	return files;
}

/** @brief 防止拼写错误或选错产品后静默退回默认配置。
 * @throws std::invalid_argument 当前入口未使用某个文件键
 */
void Profile::finish() const
{
	for (const auto &[name, field] : fields) {
		if (!field.used) {
			throw std::invalid_argument("unsupported profile option: " + name);
		}
	}
}
}
