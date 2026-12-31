#include "System/ecum.hpp"
#include "Platform/Linux/can/standalone.hpp"
#include "Platform/Linux/storage/files.hpp"
#include "RTE/gateway.hpp"
#include "Platform/Linux/os/profile.hpp"
#include <stdexcept>

namespace cp::system {
/** @brief 最小网关装配，只加载信号、路由和运行后端。
 * @return 所选后端的退出码
 * @throws std::invalid_argument 配置无效时拒绝启动
 */
int run()
{
	host::Profile profile;
	const auto signals = profile.signal_files();
	const auto routes = profile("NCU_ROUTES");
	const auto mode = profile("NCU_BACKEND").value_or("replay");
	profile.finish();
	GatewayPath gateway;
	if (routes) {
		gateway.configure(bsw::RouteTable(host::load_file(routes->c_str(), 65536)));
	}
	for (const auto &[bus, file] : signals) {
		gateway.load_signals(host::load_file(file.c_str(), 2 * 1024 * 1024), bus);
	}
	gateway.validate_signals();
	if (mode == "replay") {
		return host::replay_gateway(gateway);
	}
	if (mode == "vcan") {
		return host::serve_gateway(gateway);
	}
	throw std::invalid_argument("gateway_core supports replay or vcan");
}
}
