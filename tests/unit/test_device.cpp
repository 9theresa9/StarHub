#include "Platform/Linux/device/input.hpp"
#include <cassert>
#include <stdexcept>

/** @brief 仅检查设备选择器，不打开设备。
 * @return 全部断言通过时为零
 */
int main()
{
	using cp::host::DeviceInput;
	for (auto spec : {"gpio:0:5", "gpio:0:65535", "spi:1:0", "spi:1:255", "i2c:2:8", "i2c:2:119"}) {
		static_cast<void>(DeviceInput::parse(spec));
	}
	const DeviceInput::Driver extra[] = {
		{"mock", 2, 8, [](unsigned bus, unsigned pin) { return bus * 100 + pin; }}
	};
	const auto sample = DeviceInput::parse("mock:3:4", extra);
	assert(sample.read_once() == 304);
	for (auto invalid : {"mock:1:1", "mock:1:9"}) {
		try {
			static_cast<void>(DeviceInput::parse(invalid, extra));
			assert(false);
		} catch (const std::invalid_argument &) {
			continue;
		}
	}
	for (auto invalid : {"", "gpio:0", "gpio:-1:2", "gpio:0:65536", "spi:0:256", "i2c:1:0", "i2c:1:120", "gpio:0:1:2"}) {
		try {
			static_cast<void>(DeviceInput::parse(invalid));
			assert(false);
		} catch (const std::invalid_argument &) {
			continue;
		}
	}
	return 0;
}
