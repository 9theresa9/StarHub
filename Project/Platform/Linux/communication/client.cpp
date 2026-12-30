#include "Platform/Linux/communication/client.hpp"
#include <algorithm>
#include <curl/curl.h>
#include <mosquitto.h>
#include <openssl/rand.h>
#include <stdexcept>
#include <utility>

namespace cp::host {
/** @brief 普通回执精确匹配。仅 POLL 可携带下一条命令，回调中不做堆分配。 */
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
struct Libraries {
	Libraries()
	{
		if (curl_global_init(CURL_GLOBAL_DEFAULT) != CURLE_OK) {
			throw std::runtime_error("cannot initialize libcurl");
		}
		if (mosquitto_lib_init() != MOSQ_ERR_SUCCESS) {
			curl_global_cleanup();
			throw std::runtime_error("cannot initialize libmosquitto");
		}
	}
	~Libraries()
	{
		mosquitto_lib_cleanup();
		curl_global_cleanup();
	}
};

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

SessionClient::SessionClient(const CommunicationConfig &config)
	: cfg(config), next_check(config.reload_seconds * 1000U)
{
	if (cfg.protocol == Protocol::ble) {
		local = make_gatt(cfg.gatt);
	} else {
		static const Libraries libraries;
		active = std::make_shared<Identity>(config);
	}
	worker = std::jthread([this] { run(); });
}

SessionClient::~SessionClient()
{
	++epoch;
	jobs.close();
	worker.join();
}

void SessionClient::run()
{
	Credentials in_use;
	std::unique_ptr<Transport> channel;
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
			auto *transport = local.get();
			if (job->identity && job->identity->valid(std::time(nullptr))) {
				if (!channel || in_use != job->identity) {
					channel.reset();
					in_use = job->identity;
					const auto &settings = in_use->transport;
					channel = settings.protocol == Protocol::https ? make_https(settings) : make_mqtt(settings);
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
		results.push({job->epoch, request.kind, request.sequence, outcome, std::move(command)});
	}
}

void SessionClient::reset()
{
	poll_sent.reset();
	next_poll = 0;
	jobs.push({Action::disconnect, ++epoch});
}

bool SessionClient::reload()
{
	if (!active || candidate || reload_state == "checking" || !jobs.push({Action::reload, epoch.load()})) {
		return false;
	}
	reload_state = "checking";
	return true;
}

void SessionClient::rollback()
{
	if (candidate) {
		candidate.reset();
		reload_state = "rolled_back";
		++reload_failures;
	}
}

/** @brief 先校验，候选身份只能用于重新登录。旧队头保留到当前会话收到确认。 */
void SessionClient::update_identity(Runtime &rt)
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

void SessionClient::offline(Runtime &rt)
{
	++failures;
	rollback();
	rt.take_request();
	rt.link(false);
	reset();
	next_login = rt.time_ms() + backoff;
	backoff = std::min<Millis>(30000, backoff * 2);
}

void SessionClient::update(Runtime &rt)
{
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

/** @brief 在本轮 NvM 提交完成后投递。休眠期间不接受新请求。 */
void SessionClient::flush(Runtime &rt)
{
	auto request = rt.take_request();
	if (!rt.transport_ready() || blocked) {
		return;
	}
	if (!request && !candidate && !poll_sent && rt.time_ms() >= next_poll) {
		request = rt.command_poll();
		if (request) {
			poll_sent = rt.time_ms();
			next_poll = rt.time_ms() + 1000;
		}
	}
	if (!request || (candidate && request->kind != MessageKind::login)) {
		return;
	}
	if (!jobs.push({Action::send, epoch.load(), candidate ? candidate : active, std::move(request)})) {
		offline(rt);
	}
}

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

std::string SessionClient::status() const
{
	const auto name = cfg.protocol == Protocol::https ? "https" : cfg.protocol == Protocol::mqtts ? "mqtts" : "ble";
	return std::string("transport=") + name +
		" confirmed=" + std::to_string(confirmed) + " rejected=" + std::to_string(rejected) +
		" failures=" + std::to_string(failures);
}
}
