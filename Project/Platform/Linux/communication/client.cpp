#include "Platform/Linux/communication/client.hpp"
#include "Platform/Linux/os/thread.hpp"
#include <algorithm>
#include <openssl/rand.h>
#include <stdexcept>
#include <utility>
#include <ctime>

namespace cp::host {
/** @brief 匹配回执，只有轮询允许携带下一条命令。
 * @param[in] response 对端返回的原始文本
 * @return 请求标识、操作及可选命令格式匹配时返回真
 */
bool Exchange::matches(std::string_view response)
{
	if (response == expected) {
		return true;
	}
	if (command_prefix.empty() || !response.starts_with(command_prefix)) {
		return false;
	}
	response.remove_prefix(command_prefix.size());
	if (response.empty() || response.size() >= command.size() || response.front() == ' ' ||
	    response.back() == ' ' || response.find("  ") != response.npos) {
		return false;
	}
	for (const char ch : response) {
		if ((ch < 'A' || ch > 'Z') && (ch < '0' || ch > '9') && ch != '_' && ch != ' ') {
			return false;
		}
	}
	std::copy(response.begin(), response.end(), command.begin());
	return true;
}

namespace {
/** @brief 按统一会话契约编码请求，并按配置裁剪定位信息。
 * @param[in] cfg 传输与隐私配置
 * @param[in] request 已生成的类型化请求
 * @return 请求正文、预期回执与可选命令前缀
 */
Exchange encode(const CommunicationConfig &cfg, const SessionRequest &request)
{
	unsigned char nonce[16];
	if (RAND_bytes(nonce, sizeof(nonce)) != 1) {
		throw std::runtime_error("cannot generate request identifier");
	}
	constexpr auto hex = "0123456789abcdef";
	std::string prefix = "NCU1 " + cfg.device + " ";
	for (auto byte : nonce) {
		prefix += hex[byte >> 4];
		prefix += hex[byte & 15];
	}
	prefix += ' ';
	if (request.kind == MessageKind::login) {
		return {prefix + "LOGIN", prefix + "LOGIN_OK"};
	}
	if (request.kind == MessageKind::heartbeat) {
		return {prefix + "HEARTBEAT", prefix + "PONG"};
	}
	const auto seq = std::to_string(request.sequence);
	if (request.kind == MessageKind::poll) {
		Exchange message{prefix + "POLL " + seq + " " + request.record, prefix + "IDLE"};
		if (request.sequence != UINT64_MAX) {
			message.command_prefix = prefix + "CMD " + std::to_string(request.sequence + 1) + " ";
		}
		return message;
	}
	auto payload = request.record;
	if (!cfg.location) {
		const auto coordinates = payload.find(" lat=");
		if (coordinates != payload.npos) {
			payload.resize(coordinates);
		}
	}
	return {prefix + "UPLOAD " + seq + " " + std::to_string(request.retry) + " " + payload,
		prefix + "ACK " + seq};
}
}

/** @brief 完成凭据或 GATT 配置后启动后台交换线程。
 * @param[in] config 生命周期覆盖整个会话的传输配置
 */
SessionClient::SessionClient(const CommunicationConfig &config)
	: cfg(config), next_check(config.reload_seconds * 1000U)
{
	if (!cfg.driver.open || cfg.driver.name.empty()) {
		throw std::invalid_argument("missing transport driver");
	}
	if (cfg.driver.tls) {
		active = std::make_shared<Identity>(config);
	} else {
		local = cfg.driver.open(cfg);
		if (!local) {
			throw std::runtime_error("cannot open transport");
		}
	}
	worker = std::jthread([this] { run(); });
}

/** @brief 使旧请求失效并等待传输线程退出。 */
SessionClient::~SessionClient()
{
	++epoch;
	jobs.close();
	worker.join();
}

/** @brief 在通信线程串行处理换证、断开和阻塞式交换。
 * @note 只传递任务及结果副本，不直接改变产品状态
 */
void SessionClient::run()
{
	name_thread("sh-session");
	Credentials in_use;
	auto channel = std::move(local);
	while (const auto job = jobs.pop()) {
		if (job->action == Action::reload) {
			Credentials snapshot;
			try {
				snapshot = std::make_shared<Identity>(cfg);
			} catch (const std::exception &) {
				// 空快照通知事件循环校验失败，保留当前连接。
			}
			loaded.push(snapshot);
			continue;
		}
		if (job->action == Action::disconnect || job->epoch != epoch.load()) {
			channel.reset();
			in_use.reset();
			continue;
		}
		const auto &request = *job->request;
		auto outcome = Outcome::failed;
		std::string command;
		try {
			if (!cfg.driver.tls && !channel) {
				channel = cfg.driver.open(cfg);
			}
			auto *transport = cfg.driver.tls ? nullptr : channel.get();
			if (job->identity && job->identity->valid(std::time(nullptr))) {
				if (!channel || in_use != job->identity) {
					channel.reset();
					in_use = job->identity;
					const auto &settings = in_use->transport;
					channel = cfg.driver.open(settings);
				}
				transport = channel.get();
			}
			if (transport && job->epoch == epoch.load()) {
				auto message = encode(cfg, request);
				outcome = transport->exchange(message);
				if (outcome == Outcome::accepted) {
					command = message.command.data();
				}
			}
		} catch (const std::exception &) {
			outcome = Outcome::failed;
		}
		if (outcome == Outcome::failed) {
			channel.reset();
			in_use.reset();
		}
		if (!results.push({job->epoch, request.kind, request.sequence, outcome, std::move(command)})) {
			++lost_results;
		}
	}
}

/** @brief 撤销待提交请求，使旧代回执失效，并请求断开。 */
void SessionClient::reset()
{
	deferred.reset();
	poll_sent.reset();
	next_poll = 0;
	jobs.push({Action::disconnect, ++epoch});
}

/** @brief 提交异步凭据重载任务。
 * @return 任务已入队时返回真
 */
bool SessionClient::reload()
{
	if (!active || candidate || reload_state == "checking" || !jobs.push({Action::reload, epoch.load()})) {
		return false;
	}
	reload_state = "checking";
	return true;
}

/** @brief 放弃探测失败的候选身份，保留当前身份。 */
void SessionClient::rollback()
{
	if (candidate) {
		candidate.reset();
		reload_state = "rolled_back";
		++reload_failures;
	}
}

/** @brief 处理凭据加载、有效期和候选身份回滚。
 * @param[in,out] rt 由事件线程持有的会话端口
 */
void SessionClient::update_identity(SessionPort &rt)
{
	if (cfg.reload_seconds && rt.time_ms() >= next_check) {
		next_check = rt.time_ms() + cfg.reload_seconds * 1000U;
		reload();
	}
	if (auto snapshot = loaded.try_pop()) {
		if (!*snapshot) {
			++reload_failures;
			reload_state = "invalid";
		} else if (active->same_source(**snapshot)) {
			reload_state = "unchanged";
		} else {
			candidate = std::move(*snapshot);
			reload_state = "probing";
			reset();
			rt.link(false);
			rt.take_request();
			next_login = 0;
		}
	}
	const auto now = std::time(nullptr);
	if (candidate && !candidate->valid(now)) {
		rollback();
		reset();
		rt.link(false);
		rt.take_request();
	}
	const bool unavailable = !candidate && !active->valid(now);
	if (unavailable && !blocked) {
		reset();
		rt.link(false);
		rt.take_request();
	}
	blocked = unavailable;
}

/** @brief 断开并按指数退避设置下次登录期限。
 * @param[in,out] rt 当前产品运行时
 */
void SessionClient::offline(SessionPort &rt)
{
	++failures;
	rollback();
	rt.take_request();
	rt.link(false);
	reset();
	next_login = rt.time_ms() + backoff;
	backoff = std::min<Millis>(30000, backoff * 2);
}

/** @brief 按连接代号接收传输结果，拒绝过期命令和错误确认。
 * @param[in,out] rt 仅事件线程可写的产品运行时
 */
void SessionClient::update(SessionPort &rt)
{
	if (const auto lost = lost_results.load(); lost != seen_losses) {
		seen_losses = lost;
		offline(rt);
	}
	if (!rt.transport_ready()) {
		if (!asleep) {
			reset();
			asleep = true;
		}
		return;
	}
	asleep = false;
	if (active) {
		update_identity(rt);
	}
	if (blocked) {
		return;
	}
	while (const auto reply = results.try_pop()) {
		if (reply->epoch != epoch.load()) {
			continue;
		}
		if (reply->kind == MessageKind::poll) {
			const bool stale = !poll_sent || rt.time_ms() - *poll_sent >= 3000;
			poll_sent.reset();
			if (stale || reply->outcome == Outcome::rejected) {
				++rejected;
				continue;
			}
			if (reply->outcome == Outcome::accepted && !reply->command.empty() &&
			    !rt.accept_command(reply->sequence, reply->command)) {
				++rejected;
				continue;
			}
		}
		if (reply->outcome != Outcome::accepted) {
			if (reply->outcome == Outcome::rejected) {
				++rejected;
				if (reply->kind == MessageKind::upload) {
					continue; // 交给已有的 3 秒 ACK 超时和重试逻辑。
				}
			}
			offline(rt);
			continue;
		}
		if ((reply->kind == MessageKind::login && !rt.login()) ||
		    (reply->kind == MessageKind::upload && !rt.ack(reply->sequence))) {
			++rejected;
			continue;
		}
		if (candidate && reply->kind == MessageKind::login) {
			active = std::move(candidate);
			reload_state = "applied";
			++generation;
		}
		++confirmed;
		backoff = 1000;
	}
	if (rt.time_ms() >= next_login) {
		rt.link(true);
	}
}

/** @brief 将会话请求绑定到生成它的快照，后续 CAN 流量不延长等待代号。
 * @param[in,out] rt 单写者运行时
 * @param[in] ticket 当前状态所需的检查点代号
 * @param[in] durable 后端已发布的代号
 * @note 断链撤销未发请求，轮询超时从真正交给传输线程时开始。
 */
void SessionClient::flush(SessionPort &rt, std::uint64_t ticket, std::uint64_t durable)
{
	auto request = rt.take_request();
	if (!rt.transport_ready() || blocked) {
		deferred.reset();
		return;
	}
	if (request && (!deferred || request->kind != MessageKind::heartbeat)) {
		deferred = std::move(request);
		required = ticket;
	}
	if (!deferred && !candidate && !poll_sent && rt.time_ms() >= next_poll) {
		deferred = rt.command_poll();
		required = ticket;
	}
	if (!deferred || required > durable) {
		return;
	}
	request = std::exchange(deferred, std::nullopt);
	if (!rt.current_request(*request) || (candidate && request->kind != MessageKind::login)) {
		return;
	}
	if (request->kind == MessageKind::poll) {
		const auto current = rt.command_poll();
		if (!current || current->sequence != request->sequence) {
			return;
		}
		poll_sent = rt.time_ms();
		next_poll = rt.time_ms() + 1000;
	}
	if (!jobs.push({Action::send, epoch.load(), candidate ? candidate : active, std::move(request)})) {
		offline(rt);
	}
}

/** @brief 查询当前凭据状态，禁止输出私钥和原始证书。
 * @return 证书有效期与重载统计
 */
std::string SessionClient::certificate_status() const
{
	if (!active) {
		return "CERT state=DISABLED";
	}
	const auto now = std::time(nullptr);
	const auto left = active->valid(now) ? active->expires - now : 0;
	const auto state = !left ? "INVALID" : (left <= 30 * 86400 ? "EXPIRING" : "VALID");
	return std::string("CERT state=") + state + " seconds_left=" + std::to_string(left) +
	       " generation=" + std::to_string(generation) + " reload=" + std::string(reload_state) +
	       " failures=" + std::to_string(reload_failures);
}

/** @brief 汇总统一通信层运行状态。
 * @return 当前协议和确认、拒绝、失败次数
 */
std::string SessionClient::status() const
{
	return std::string("transport=") + cfg.driver.name +
		" confirmed=" + std::to_string(confirmed) + " rejected=" + std::to_string(rejected) +
		" failures=" + std::to_string(failures) + " request_peak=" + std::to_string(jobs.peak()) +
		" result_peak=" + std::to_string(results.peak()) + " result_lost=" + std::to_string(lost_results.load()) +
		" request_rejected=" + std::to_string(jobs.refusals()) + " retry_at=" + std::to_string(next_login) +
		" epoch=" + std::to_string(epoch.load());
}
}
