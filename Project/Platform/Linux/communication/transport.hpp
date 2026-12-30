#pragma once
#include "Platform/Linux/communication/config.hpp"
#include <memory>
#include <string>
#include <string_view>

namespace cp::host {
struct Exchange {
	std::string request, expected;
	bool matches(std::string_view response) const { return response == expected; }
};
enum class Outcome { accepted, rejected, failed };

/** @brief 只在通信线程执行，业务确认必须完全匹配本次请求。 */
struct Transport {
	virtual ~Transport() = default;
	virtual Outcome exchange(const Exchange &message) = 0;
};
std::unique_ptr<Transport> make_gatt(const GattEndpoint &endpoint);
std::unique_ptr<Transport> make_https(const CommunicationConfig &config);
std::unique_ptr<Transport> make_mqtt(const CommunicationConfig &config);
}
