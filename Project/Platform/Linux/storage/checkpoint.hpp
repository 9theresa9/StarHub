#pragma once
#include "Platform/Linux/os/fd.hpp"
#include "BSW/Storage/nvm.hpp"
#include "BSW/Security/csm.hpp"
#include <optional>

namespace cp::host {
struct Settings;
class Storage {
	bsw::NvM &memory;
	std::string path;
	std::optional<Fd> lock;
	std::optional<bsw::Key> key;
public:
	Storage(bsw::NvM &state, const Settings &settings);
	void commit() const;
};
}
