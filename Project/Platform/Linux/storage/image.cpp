#include "Platform/Linux/storage/image.hpp"
#include "Platform/Linux/os/settings.hpp"
#include "Platform/Linux/storage/files.hpp"
#include "BSW/Security/csm.hpp"
#include <exception>

namespace cp::host {
/** @brief 从指定的固件、签名和公钥文件验证升级包。
 * @param[in] files 三个输入文件的位置
 * @return 文件缺失、读取错误或验证失败均返回假
 */
bool signed_image(const ImageFiles &files)
{
	if (files.image.empty() || files.signature.empty() || files.public_key.empty()) {
		return false;
	}
	try {
		return bsw::verify(load_file(files.image.c_str(), 16U << 20),
				   load_file(files.signature.c_str(), 64),
				   load_file(files.public_key.c_str(), 32));
	} catch (const std::exception &) {
		return false;
	}
}
}
