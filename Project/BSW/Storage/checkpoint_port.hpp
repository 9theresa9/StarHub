#pragma once
#include <string>

namespace cp::bsw {
/** @brief 单写者产生一致快照，后端只消费不可变字节。
 * @note enabled、dirty、capture 由调度线程调用。persist 必须独立于活动 NvM。
 */
struct CheckpointPort {
	virtual bool enabled() const = 0;
	virtual bool dirty() const = 0;
	virtual std::string capture() = 0;
	virtual void persist(const std::string &snapshot) const = 0;
	virtual ~CheckpointPort() = default;
};
}
