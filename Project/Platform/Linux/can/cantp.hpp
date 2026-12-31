#pragma once
#include "BSW/Communication/routes.hpp"

namespace cp { class Runtime; }
namespace cp::host {
void bind_isotp(int fd, int index, const bsw::LocalDiagnostic &link);
bool dispatch_isotp(int fd, Runtime &runtime);
}
