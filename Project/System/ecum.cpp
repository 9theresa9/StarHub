#include "System/ecum.hpp"
#include "Platform/Linux/can/matrices.hpp"
#include "Platform/Linux/recorder/recorder.hpp"
#include <iostream>
#include "Platform/Linux/storage/files.hpp"
#include "Platform/Linux/storage/route_store.hpp"
#include "BSW/Storage/nvm.hpp"
#include "Platform/Linux/bench/replay.hpp"
#include "Platform/Linux/os/reactor.hpp"
#include "Platform/Linux/os/settings.hpp"
#include "Platform/Linux/storage/checkpoint.hpp"
#include "Platform/Linux/storage/image.hpp"
#include "RTE/runtime.hpp"
#include <utility>

namespace cp::system {
/** @brief 在恢复完成后装配完整产品并选定后端。
 * @return 所选后端的退出码
 * @throws std::exception 配置、恢复、关键 I/O 失败时由 main 统一处理
 */
int run()
{
	auto settings = host::read_settings();
	bsw::NvM memory;
	host::Storage storage(memory, settings);
	// 先恢复存档，再构造使用它的 RTE。依赖对象都比运行时活得久。
	Runtime runtime(memory, [&settings] {
		if (settings.firmware) {
			return host::signed_image(*settings.firmware);
		}
		return settings.backend == host::Backend::replay;
	});
	if (settings.with_bus) {
		runtime.require_speed_observation();
	}
	if (settings.virtual_ble || settings.battery_sensor) {
		runtime.enable_peripheral(settings.virtual_ble);
	}
	if (settings.virtual_modem || settings.modem) {
		runtime.enable_modem(settings.virtual_modem);
	}
	{
		auto matrices = host::load_matrices(settings.signals);
		if (settings.routes && settings.backend == host::Backend::service) {
			settings.route_store = std::make_shared<host::RouteStore>(*settings.routes,
				settings.route_state.value_or(*settings.routes + ".active"), matrices.catalog);
			runtime.load_routes(settings.route_store->initial(), matrices.catalog);
		} else if (settings.routes) {
			runtime.load_routes(host::load_file(settings.routes->c_str(), 65536), matrices.catalog);
		}
		for (auto &[bus, matrix] : matrices.signals) {
			runtime.load_signals(std::move(matrix), bus);
		}
		runtime.validate_signals();
	}
	storage.finish_recovery();
	if (settings.backend == host::Backend::replay) {
		auto recorder = host::Recorder::attach(runtime, settings);
		const int result = host::replay(runtime, storage);
		if (recorder) {
			recorder->finish(runtime.time_ms());
			std::cout << recorder->status() << std::endl;
		}
		return result;
	}
	return host::serve(runtime, storage, settings, [&storage](const bsw::Key &candidate) {
		return storage.uses_key(candidate);
	});
}
}
