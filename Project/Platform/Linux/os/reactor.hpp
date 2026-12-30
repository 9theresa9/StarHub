#pragma once

namespace cp { class Runtime; }
namespace cp::host {
class Storage;
struct Settings;
int serve(Runtime &rt, Storage &storage, const Settings &settings);
}
