#pragma once
#include "Platform/Linux/cloud/config.hpp"
#include <memory>
#include <string>

namespace cp::host {
struct Exchange {
	std::string request, expected;
};
enum class Outcome { accepted, rejected, failed };

/** @brief 只在通信线程执行，业务确认必须完全匹配本次请求。 */
struct Transport {
	virtual ~Transport() = default;
	virtual Outcome exchange(const Exchange &message) = 0;
};
std::unique_ptr<Transport> make_https(const CloudConfig &config);
std::unique_ptr<Transport> make_mqtt(const CloudConfig &config);
}
