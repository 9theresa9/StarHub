#pragma once
#include "BSW/Communication/wire.hpp"
#include "BSW/Diagnostics/dcm.hpp"

namespace cp::bsw {
/** @brief 单测试仪、单逻辑地址。路由激活和诊断会话都随 TCP 连接销毁。 */
class DoIP {
	bool activated = false;
	Dcm dcm;
public:
	void request(Writer &out, View frame, const Dem &dem, Millis now);
};
}
