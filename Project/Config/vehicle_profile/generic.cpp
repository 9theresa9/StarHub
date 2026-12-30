#include "BSW/Communication/types.hpp"

namespace cp::bsw {
/** @brief 仅用于合成乘用车。ID 和量纲由车型配置拥有。 */
std::span<const Route> profile()
{
	static constexpr Route routes[] = {
		{0x123, 2, Signal::speed, Group::drive, {0, 16}},
		{0x125, 2, Signal::none, Group::body},
		{0x126, 2, Signal::battery, Group::energy, {0, 8}, {8, 8}},
		{0x127, 1, Signal::charging, Group::energy, {0, 8}}
	};
	return routes;
}
}
