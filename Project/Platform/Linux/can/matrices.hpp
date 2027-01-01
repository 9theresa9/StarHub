#pragma once
#include "BSW/Communication/database.hpp"

namespace cp::host {
/** @brief 启动期同时生成矩阵和名称索引，两者来自同一份文件内容。 */
struct Matrices {
	std::map<char, bsw::Database> signals;
	bsw::FrameCatalog catalog;
};
using DbcReader = bsw::Database (*)(std::string_view, bsw::FrameNames &);
Matrices load_matrices(const std::map<char, std::string> &files, DbcReader reader = bsw::Database::from_dbc);
}
