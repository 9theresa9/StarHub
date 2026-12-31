#include "BSW/Communication/sd.hpp"

namespace cp::bsw {
/** @brief 仅接受包含一个条目的单播能力声明。
 * @param[in] query 已检查总长度的 SD 数据报
 * @return 消息头、版本和条目长度正确时为真
 */
static bool sd_header(View query)
{
	return read_be(query.first(4)) == 0xffff8100 && read_be(query.subspan(4, 4)) == query.size() - 8 &&
		!read_be(query.subspan(8, 2)) && read_be(query.subspan(10, 2)) &&
		read_be(query.subspan(12, 4)) == 0x01010200 && (query[16] & 0x7fU) == 0x40 &&
		read_be(query.subspan(17, 7)) == 16;
}

/** @brief 应答共享服务发现的发送会话序号。
 * @param[out] out 目标缓冲区
 * @param[in] length 从请求标识符开始的字节数
 */
void Discovery::header(Writer &out, unsigned length)
{
	if (++session == 0) {
		reboot = false;
		session = 1;
	}
	append_be(out, 0xffff8100, 4);
	append_be(out, length, 4);
	append_be(out, session, 4);
	append_be(out, 0x01010200, 4);
	append_be(out, reboot ? 0xc0000000U : 0x40000000U, 4);
	append_be(out, 16, 4);
}

/** @brief 为符合单播能力及版本约束的服务查询生成应答。
 * @param[in] query 完整的 FindService 报文
 * @param[out] out 有界应答缓冲
 * @param[in] address 服务的 IPv4 地址
 * @param[in] port 目标服务端口
 * @return 成功生成 OfferService 时返回真
 */
bool Discovery::offer(View query, Writer &out, std::uint32_t address, std::uint16_t port)
{
	if (query.size() != 44 || !sd_header(query) || read_be(query.subspan(24, 4)) ||
	    read_be(query.subspan(28, 2)) != service_id || read_be(query.last(4))) {
		return false;
	}
	const auto instance = read_be(query.subspan(30, 2));
	const auto minor = read_be(query.subspan(36, 4));
	if ((instance != 1 && instance != 0xffff) || (query[32] != 1 && query[32] != 0xff) ||
	    (minor != 0 && minor != 0xffffffffU)) {
		return false;
	}
	header(out, 48);
	append_be(out, 0x01000010, 4); // OfferService，引用第一个 IPv4 Endpoint Option。
	append_be(out, service_id, 2);
	append_be(out, 1, 2);
	append_be(out, 0x01000003, 4); // 主版本 1，TTL 3 秒。
	append_be(out, 0, 4);
	append_be(out, 12, 4);
	append_be(out, 0x00090400, 4);
	append_be(out, address, 4);
	append_be(out, 6, 2);
	append_be(out, port, 2);
	return true;
}

/** @brief 接收单条订阅或退订，端点必须等于回环报文来源，禁止地址重定向。
 * @param[in] query 完整数据报
 * @param[out] out 订阅确认，合法退订无应答
 * @param[in] source 已确认回环地址的 UDP 源端口
 * @param[in] now 单调毫秒
 * @return 完成本次处理时为真，包括拒绝确认
 */
bool Discovery::subscribe(View query, Writer &out, std::uint16_t source, Millis now)
{
	if (!group || !event || source < 1024 || query.size() != 56 || !sd_header(query) ||
	    read_be(query.subspan(24, 4)) != 0x06000010 || read_be(query.subspan(28, 2)) != service_id ||
	    read_be(query.subspan(30, 2)) != 1 || query[32] != 1 || read_be(query.subspan(36, 2)) > 15 ||
	    read_be(query.subspan(38, 2)) != group || read_be(query.subspan(40, 4)) != 12 ||
	    read_be(query.subspan(44, 4)) != 0x00090400 || read_be(query.subspan(48, 4)) != 0x7f000001 ||
	    read_be(query.subspan(52, 2)) != 17 || read_be(query.last(2)) != source) {
		return false;
	}
	advance(now, true);
	const auto ttl = read_be(query.subspan(33, 3));
	const bool owner = subscriber == source && counter == query[37];
	if (!ttl) {
		if (owner) {
			subscriber = 0;
		}
		return owner;
	}
	const bool accept = ttl <= max_ttl && (!subscriber || owner);
	if (accept) {
		if (!owner) {
			next = now + heartbeat_ms;
		}
		subscriber = source;
		counter = query[37];
		expires = now + ttl * 1000;
	}
	header(out, 36);
	append_be(out, 0x07000000, 4);
	out.append(query.subspan(28, 5));
	append_be(out, accept ? ttl : 0, 3);
	out.append(query.subspan(36, 4));
	append_be(out, 0, 4);
	return true;
}

/** @brief 睡眠或租期结束时清空订阅。
 * @param[in] now 单调毫秒
 * @param[in] awake 当前电源许可
 */
void Discovery::advance(Millis now, bool awake)
{
	if (!awake || now >= expires) {
		subscriber = 0;
	}
}

/** @brief 每个配置周期最多发布一个空载心跳，不补发过期样本。
 * @param[out] out SOME/IP 通知头
 * @param[in] now 单调毫秒
 * @return 回环目标端口，零表示无通知
 */
std::uint16_t Discovery::heartbeat(Writer &out, Millis now)
{
	if (!subscriber || now >= expires || now < next) {
		return 0;
	}
	next = now + heartbeat_ms;
	if (++notification == 0) {
		notification = 1;
	}
	append_be(out, service_id, 2);
	append_be(out, event, 2);
	append_be(out, 8, 4);
	append_be(out, notification, 4);
	append_be(out, 0x01010200, 4);
	return subscriber;
}
}
