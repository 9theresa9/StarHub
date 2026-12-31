#pragma once
#include "BSW/Communication/types.hpp"
#include <functional>
#include <utility>

namespace cp::bsw {
/** @brief ECU 抽象边界，平台只需提供非阻塞发送操作。 */
class CanIf {
public:
	using Observer = std::function<void(char, bool)>;
	void observe(Observer callback) { observer = std::move(callback); }
	using Sender = std::function<bool(const Frame &)>;
	void connect(Sender target) { sender = std::move(target); }
	void set_online(bool enabled) { online = enabled; }
	bool send(const Frame &frame) const;
	static bool accepts(const Frame &frame);
private:
	Sender sender;
	Observer observer;
	bool online = true;
};
}
