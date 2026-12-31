#pragma once
#include <cstdint>
#include <string>

namespace cp {
/** @brief 车型网络配置，端口为零表示禁用，设备绑定由平台执行。 */
struct EthernetConfig {
	std::uint16_t someip = 0; ///< 认证快照 TCP 端口
	std::uint16_t doip = 0; ///< 本机只读诊断 TCP 端口
	std::string secret; ///< 独立的认证密钥文件路径
	std::uint16_t sd = 0; ///< 服务发现 UDP 端口
	std::uint16_t event_group = 0, event_id = 0; ///< 回环心跳实验，两项均为零时禁用
	unsigned max_ttl = 30, heartbeat_ms = 500; ///< 订阅租期上限（秒）与通知间隔（毫秒）
	std::uint16_t vlan = 0; ///< VID 为零时使用回环地址
	std::uint16_t service_id = 0x5100, tester = 0x0e00, entity = 0x1000;
	std::uint16_t request_id = 0x5101, response_id = 0x5102; ///< 同一方向的 E2E 和 SecOC 共用 Data ID
	std::string interface; ///< 已配置的 VLAN 子接口
};
}
