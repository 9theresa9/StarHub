#include "System/ecum.hpp"
#include "Platform/Linux/recorder/recorder.hpp"
#include <iostream>
#include "Platform/Linux/storage/files.hpp"
#include "BSW/Storage/nvm.hpp"
#include "Platform/Linux/bench/replay.hpp"
#include "Platform/Linux/os/reactor.hpp"
#include "Platform/Linux/os/settings.hpp"
#include "Platform/Linux/storage/checkpoint.hpp"
#include "Platform/Linux/storage/image.hpp"
#include "RTE/runtime.hpp"

namespace cp::system {
int run()
{
	const auto settings = host::read_settings();
	bsw::NvM memory;
	host::Storage storage(memory, settings);
	// 先恢复存档，再构造使用它的 RTE。依赖对象都比运行时活得久。
	Runtime runtime(memory, [&settings] {
		if (settings.firmware) {
			return host::signed_image(*settings.firmware);
		}
		return settings.backend == host::Backend::replay;
	});
	if (settings.virtual_ble || settings.battery_sensor) {
		runtime.enable_peripheral(settings.virtual_ble);
	}
	if (settings.virtual_modem || settings.modem) {
		runtime.enable_modem(settings.virtual_modem);
	}
	if (settings.signals) {
		runtime.load_signals(host::load_file(settings.signals->c_str(), 2 * 1024 * 1024));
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
	return host::serve(runtime, storage, settings);
}
}
