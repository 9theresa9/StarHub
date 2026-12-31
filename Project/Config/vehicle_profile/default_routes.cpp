#include "BSW/Communication/routes.hpp"

namespace cp::bsw {
/** @brief 未提供配置时保留旧合成示例。单独导入信号表不授予发送权限。
 * @param[in] synthetic 是否安装合成车型的白名单
 */
RouteTable::RouteTable(bool synthetic)
{
	collectors[0] = true;
	names[0] = "vcan0";
	names[1] = "vcan1";
	if (synthetic) {
		for (const auto &route : profile()) {
			Rule rule{route.length, route.group};
			rule.outlets[rule.outlet_count++] = 'B';
			rule.target_id = route.id;
			add('A', route.id, rule);
		}
	}
}
}
