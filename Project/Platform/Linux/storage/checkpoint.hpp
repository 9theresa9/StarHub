#pragma once
#include "Platform/Linux/os/fd.hpp"
#include "BSW/Storage/nvm.hpp"
#include "BSW/Security/csm.hpp"
#include <optional>

namespace cp::host {
struct Settings;
class Storage {
	bsw::NvM &memory;
	std::string path, pending, binding;
	bool recovering = false;
	std::optional<Fd> lock;
	std::optional<bsw::Key> key;
public:
	Storage(bsw::NvM &state, const Settings &settings);
	bool uses_key(const bsw::Key &candidate) const;
	void finish_recovery();
	void commit() const;
};
}
