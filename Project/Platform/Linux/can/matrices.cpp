#include "Platform/Linux/can/matrices.hpp"
#include "Platform/Linux/storage/files.hpp"
#include <stdexcept>

namespace cp::host {
/** @brief 在打开端口前一次读取所有配置，保留旧矩阵的任意文件名。
 * @param[in] files 单文件或按逻辑源通道指定的路径
 * @param[in] reader 装配方指定的 DBC 解析器，同步使用输入视图
 * @return 持有采集矩阵和路由名称索引的启动配置
 * @throws std::exception 文件不可读、超出容量或解析失败时中止装配
 */
Matrices load_matrices(const std::map<char, std::string> &files, DbcReader reader)
{
	Matrices result;
	for (const auto &[bus, file] : files) {
		const auto data = load_file(file.c_str(), 2 * 1024 * 1024);
		const auto start = data.find_first_not_of(" \t\r\n\f\v");
		if (start != data.npos && data.compare(start, 4, "NCU2") == 0) {
			result.signals.try_emplace(bus, data);
		} else if (reader) {
			result.signals.emplace(bus, reader(data, result.catalog[bus]));
		} else {
			throw std::invalid_argument("missing DBC reader");
		}
	}
	return result;
}
}
