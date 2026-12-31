#include "Platform/Linux/device/input.hpp"
#include "Platform/Linux/os/fd.hpp"
#include <charconv>
#include <fcntl.h>
#include <linux/gpio.h>
#include <linux/i2c-dev.h>
#include <stdexcept>
#include <string>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace cp::host {
/** @brief 限定为内核设备编号，拒绝路径与多余参数。
 * @param[in] value 十进制字段
 * @return 校验后的设备编号
 */
static unsigned index_of(std::string_view value)
{
	unsigned result = 0;
	const auto end = value.data() + value.size();
	const auto parsed = std::from_chars(value.data(), end, result);
	if (parsed.ptr != end || parsed.ec != std::errc{} || result > 65535) {
		throw std::invalid_argument("invalid input index");
	}
	return result;
}

/** @brief 拒绝普通文件及末级符号链接。
 * @param[in] path 驱动根据数字编号生成的路径
 * @return 当前调用独占的设备句柄
 */
static int open_device(const std::string &path)
{
	const int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
	check(fd);
	struct stat info{};
	if (fstat(fd, &info) || !S_ISCHR(info.st_mode)) {
		close(fd);
		throw std::runtime_error("expected character device");
	}
	return fd;
}

/** @brief 读取指定 GPIO 的逻辑电平。
 * @param[in] controller 芯片编号
 * @param[in] selector 线偏移
 * @return 单个电平值
 */
static unsigned gpio_read(unsigned controller, unsigned selector)
{
	Fd device(open_device("/dev/gpiochip" + std::to_string(controller)));
	gpio_v2_line_request request{};
	request.offsets[0] = selector;
	request.num_lines = 1;
	request.config.flags = GPIO_V2_LINE_FLAG_INPUT;
	check(ioctl(device.get(), GPIO_V2_GET_LINE_IOCTL, &request));
	Fd line(request.fd);
	gpio_v2_line_values values{};
	values.mask = 1;
	check(ioctl(line.get(), GPIO_V2_LINE_GET_VALUES_IOCTL, &values));
	return static_cast<unsigned>(values.bits & 1U);
}

/** @brief 完整读取一个字节，短读即失败。
 * @param[in] device 已选中目标的设备
 * @return 无符号采样值
 */
static unsigned read_byte(const Fd &device)
{
	unsigned char sample = 0;
	if (read(device.get(), &sample, 1) != 1) {
		throw std::runtime_error("device read failed");
	}
	return sample;
}

/** @brief 从已确认读协议的 SPI 从机获取一个字节。
 * @param[in] controller 控制器编号
 * @param[in] selector 片选号
 * @return 外设输出值
 */
static unsigned spi_read(unsigned controller, unsigned selector)
{
	Fd device(open_device("/dev/spidev" + std::to_string(controller) + "." + std::to_string(selector)));
	return read_byte(device);
}

/** @brief 读取 I²C 目标当前指针指向的字节。
 * @param[in] controller 控制器编号
 * @param[in] selector 七位设备地址
 * @return 外设输出值
 */
static unsigned i2c_read(unsigned controller, unsigned selector)
{
	Fd device(open_device("/dev/i2c-" + std::to_string(controller)));
	check(ioctl(device.get(), I2C_SLAVE, static_cast<unsigned long>(selector)));
	return read_byte(device);
}

/** @brief 按名称绑定读取函数，拒绝重复注册、非法地址和空回调。
 * @param[in] spec 名称、控制器和选择器
 * @param[in] extra 启动时注入的附加输入源
 * @return 不借用注册表内存的采样端口
 */
DeviceInput DeviceInput::parse(std::string_view spec, std::span<const Driver> extra)
{
	const auto first = spec.find(':');
	const auto last = spec.rfind(':');
	if (first == last) {
		throw std::invalid_argument("expected driver:controller:selector");
	}
	const auto type = spec.substr(0, first);
	const auto bus = index_of(spec.substr(first + 1, last - first - 1));
	const auto target = index_of(spec.substr(last + 1));
	static constexpr Driver builtin[] = {
		{"gpio", 0, 65535, gpio_read},
		{"spi", 0, 255, spi_read},
		{"i2c", 8, 119, i2c_read}
	};
	const Driver *selected = nullptr;
	const auto bind = [&](const Driver &driver) {
		if (driver.name == type) {
			if (selected || type.empty() || !driver.read || target < driver.minimum || target > driver.maximum) {
				throw std::invalid_argument("invalid or duplicate input binding");
			}
			selected = &driver;
		}
	};
	for (const auto &driver : builtin) {
		bind(driver);
	}
	for (const auto &driver : extra) {
		bind(driver);
	}
	if (!selected) {
		throw std::invalid_argument("unsupported input");
	}
	return {bus, target, selected->read};
}

/** @brief 按解析时确认的端口执行一次读取。
 * @return 无符号采样值
 */
unsigned DeviceInput::read_once() const
{
	return reader(controller, selector);
}
}
