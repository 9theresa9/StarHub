#include "Platform/Linux/communication/transport.hpp"
#if NCU_WITH_HTTPS
#include <curl/curl.h>
#endif
#if NCU_WITH_MQTTS
#include <mosquitto.h>
#endif
#include <stdexcept>

namespace cp::host {
namespace {
#if NCU_WITH_HTTPS
/** @brief 仅在选择 HTTPS 后初始化进程级 curl 资源。 */
struct CurlLibrary {
	CurlLibrary()
	{
		if (curl_global_init(CURL_GLOBAL_DEFAULT) != CURLE_OK) {
			throw std::runtime_error("cannot initialize libcurl");
		}
	}
	~CurlLibrary() { curl_global_cleanup(); }
};
#endif

#if NCU_WITH_MQTTS
/** @brief 仅在选择 MQTTS 后初始化进程级 Mosquitto 资源。 */
struct MqttLibrary {
	MqttLibrary()
	{
		if (mosquitto_lib_init() != MOSQ_ERR_SUCCESS) {
			throw std::runtime_error("cannot initialize libmosquitto");
		}
	}
	~MqttLibrary() { mosquitto_lib_cleanup(); }
};
#endif
}

/** @brief 在启动期按名称选择传输工厂，未知名称拒绝启动。
 * @param[in] name 配置中的传输名称
 * @return 创建函数、默认端口和接入条件
 */
TransportDriver transport_driver([[maybe_unused]] std::string_view name)
{
#if NCU_WITH_BLE
	if (name == "ble") {
		return {"ble", false, false, 0, make_gatt};
	}
#endif
#if NCU_WITH_HTTPS
	if (name == "https") {
		static const CurlLibrary library;
		return {"https", true, true, 443, make_https};
	}
#endif
#if NCU_WITH_MQTTS
	if (name == "mqtts") {
		static const MqttLibrary library;
		return {"mqtts", true, true, 8883, make_mqtt};
	}
#endif
	throw std::invalid_argument("unsupported transport");
}
}
