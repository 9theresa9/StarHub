#pragma once
#include "BSW/Communication/someip.hpp"
#include "BSW/Diagnostics/doip.hpp"

namespace cp {
/** @brief 以太网端点只读端口，平台拥有 TCP 连接与会话寿命。 */
struct EthernetPort {
	virtual Millis time_ms() const = 0;
	virtual bool awake() const = 0;
	virtual bsw::Snapshot snapshot() const = 0;
	virtual void diagnostic_ip(bsw::DoIP &session, bsw::Writer &out, bsw::View frame) const = 0;
	virtual ~EthernetPort() = default;
};
}
