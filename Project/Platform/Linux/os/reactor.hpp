#pragma once
#include "Platform/Linux/ethernet/server.hpp"
#include "BSW/Storage/checkpoint_port.hpp"
#include "Platform/Linux/can/frame_port.hpp"

namespace cp { class Runtime; }
namespace cp::host {
struct Settings;
int serve(Runtime &rt, bsw::CheckpointPort &storage, const Settings &settings,
	  KeyConflict conflict, FrameDrivers drivers = FrameDrivers{});
}
