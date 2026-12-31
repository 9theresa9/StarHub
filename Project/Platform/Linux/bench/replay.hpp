#pragma once
#include "BSW/Storage/checkpoint_port.hpp"

namespace cp { class Runtime; }
namespace cp::host {
int replay(Runtime &rt, bsw::CheckpointPort &storage);
}
