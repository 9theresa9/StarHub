#pragma once
#include "Application/ota_service/ota_service.hpp"
#include <functional>
#include <optional>
#include <utility>

namespace cp {
/** @brief 升级组件的调用端口。同步回放与异步服务共用单个在途验签槽。 */
class UpdateFlow {
public:
	enum class Source { local, remote };
	enum class Result { refused, applied, pending, invalid_image };
private:
	asw::Upgrade component;
	std::function<bool()> verify, enqueue;
	std::optional<Source> pending;
	Result apply(bool valid, Millis now, Conditions conditions);
public:
	explicit UpdateFlow(std::function<bool()> verifier) : verify(std::move(verifier)) {}
	void bind(std::function<bool()> submit) { enqueue = std::move(submit); }
	const asw::Upgrade &state() const { return component; }
	std::optional<Source> waiting() const { return pending; }
	bool run(Millis now, Conditions conditions) { return component.run(now, conditions); }
	Result request(UpdateRequest action, Source source, Millis now, Conditions conditions);
	Result complete(bool valid, bool authorized, Millis now, Conditions conditions);
};
}
