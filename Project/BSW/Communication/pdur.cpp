#include "BSW/Communication/pdur.hpp"
#include "BSW/Communication/canif.hpp"
#include "BSW/Communication/com.hpp"

namespace cp::bsw {
/** @brief 转发与采集独立结算。应用队列满或平台离线时不重发网关帧。 */
RouteResult PduR::receive(Frame frame, const RoutingPolicy &policy, Millis now)
{
	if (!CanIf::accepts(frame)) {
		return {RouteState::rejected};
	}
	if (database) {
		return database->receive(frame, policy.awake, now);
	}
	for (const auto &route : profile()) {
		if (frame.id != route.id) {
			continue;
		}
		if (frame.length != route.length) {
			return {RouteState::bad_length};
		}
		RouteResult result{RouteState::blocked};
		if (policy.forwards(route.group)) {
			frame.bus = 'B';
			const bool sent = online && transmit && transmit(frame);
			result.state = sent ? RouteState::forwarded : RouteState::failed;
		}
		// 组控制只影响发往 B 的路径，休眠同时抑制本地采集。
		if (policy.awake && route.signal != Signal::none) {
			result.samples[0] = Com::unpack(route, frame);
			result.collected = true;
		}
		return result;
	}
	return {RouteState::unmatched};
}
}
