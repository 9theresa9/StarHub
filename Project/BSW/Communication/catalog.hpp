#pragma once
#include <map>
#include <string>

namespace cp::bsw {
/** @brief 报文目录仅提供标准标识符与有效字节数，不包含出口权限。 */
struct FrameSpec {
	unsigned id, length;
};
using FrameNames = std::map<std::string, FrameSpec>;
using FrameCatalog = std::map<char, FrameNames>; ///< 零键为单文件目录，其他键限定源通道
}
