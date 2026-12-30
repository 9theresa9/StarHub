#pragma once

namespace cp { class Runtime; }
namespace cp::host {
class Storage;
int replay(Runtime &rt, Storage &storage);
}
