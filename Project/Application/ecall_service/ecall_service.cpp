#include "Application/ecall_service/ecall_service.hpp"

namespace cp::asw {
/** @brief 锁存紧急请求并发布一次 SOS 事件。
 * @param[in,out] out 应用事件端口
 */
void Emergency::trigger(Outputs &out)
{
	pending = true;
	++count;
	out.publish(Event::sos);
}
}
