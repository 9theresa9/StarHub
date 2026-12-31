#pragma once
#include "Platform/Linux/os/fd.hpp"
#include "BSW/Communication/pdur.hpp"
#include <memory>
#include <optional>
#include <string>

namespace cp::host {
/** @brief 启动期恢复已提交表，进入运行后仅维护线程访问。 */
class RouteStore {
	const std::string source, state;
	std::string active;
	std::optional<Fd> lock;
	bool published = false, syncing = false;
	void acquire();
	void save(const std::string &text);
public:
	RouteStore(std::string candidate, std::string snapshot);
	const std::string &initial() const { return active; }
	void activate();
	std::unique_ptr<bsw::PduR::Prepared> commit(bool isotp);
	bool uncertain() const { return syncing; }
};
}
