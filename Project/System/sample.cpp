#include "System/ecum.hpp"
#include "Platform/Linux/device/input.hpp"
#include "Platform/Linux/os/profile.hpp"
#include <iostream>
#include <stdexcept>

namespace cp::system {
/** @brief 仅在独立进程显式请求时访问一个外设。
 * @return 成功输出单次采样值时返回零
 */
int run()
{
	host::Profile profile;
	const auto source = profile("NCU_INPUT");
	profile.finish();
	if (!source) {
		throw std::invalid_argument("missing NCU_INPUT");
	}
	const auto device = host::DeviceInput::parse(*source);
	const auto value = device.read_once();
	std::cout << "SAMPLE input=" << *source << " value=" << value << '\n';
	return std::cout ? 0 : 1;
}
}
