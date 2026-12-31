#pragma once
#include <string_view>
#include <span>

namespace cp::host {
/** @brief 独立采样进程使用的 Linux 设备输入端。 */
struct DeviceInput {
	using Reader = unsigned (*)(unsigned controller, unsigned selector);
	struct Driver {
		std::string_view name;
		unsigned minimum, maximum;
		Reader read;
	};
	static DeviceInput parse(std::string_view spec, std::span<const Driver> extra = std::span<const Driver>{});
	unsigned read_once() const;
private:
	const unsigned controller, selector;
	Reader reader;
	DeviceInput(unsigned bus, unsigned target, Reader callback)
		: controller(bus), selector(target), reader(callback) {}
};
}
