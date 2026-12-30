#include "Platform/Linux/cloud/client.hpp"
#include <algorithm>
#include <curl/curl.h>
#include <mosquitto.h>
#include <openssl/rand.h>
#include <stdexcept>

namespace cp::host {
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

Exchange encode(const CloudConfig &cfg, const CloudRequest &request)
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
	if (request.kind == CloudKind::login) {
		return {prefix + "LOGIN", prefix + "LOGIN_OK"};
	}
	if (request.kind == CloudKind::heartbeat) {
		return {prefix + "HEARTBEAT", prefix + "PONG"};
	}
	const auto seq = std::to_string(request.sequence);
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

CloudClient::CloudClient(const CloudConfig &config)
	: cfg(config), active(std::make_shared<Identity>(config)), next_check(config.reload_seconds * 1000U)
{
	static const Libraries libraries;
	worker = std::jthread([this] { run(); });
}

CloudClient::~CloudClient()
{
	++epoch;
	jobs.close();
	worker.join();
}

void CloudClient::run()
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
		try {
			if (job->identity->valid(std::time(nullptr))) {
				if (!channel || in_use != job->identity) {
					channel.reset();
					in_use = job->identity;
					const auto &settings = in_use->transport;
					channel = settings.protocol == Protocol::https ? make_https(settings) : make_mqtt(settings);
				}
				if (job->epoch == epoch.load()) {
					outcome = channel->exchange(encode(cfg, request));
				}
			}
		} catch (const std::exception &) {
			outcome = Outcome::failed;
		}
		if (outcome == Outcome::failed) {
			channel.reset();
			in_use.reset();
		}
		results.push({job->epoch, request.kind, request.sequence, outcome});
	}
}

void CloudClient::reset()
{
	jobs.push({Action::disconnect, ++epoch});
}

bool CloudClient::reload()
{
	if (candidate || reload_state == "checking" || !jobs.push({Action::reload, epoch.load()})) {
		return false;
	}
	reload_state = "checking";
	return true;
}

void CloudClient::rollback()
{
	if (candidate) {
		candidate.reset();
		reload_state = "rolled_back";
		++reload_failures;
	}
}

/** @brief 先校验，候选身份只能用于重新登录。旧队头保留到当前会话收到确认。 */
void CloudClient::update_identity(Runtime &rt)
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

void CloudClient::offline(Runtime &rt)
{
	++failures;
	rollback();
	rt.take_request();
	rt.link(false);
	reset();
	next_login = rt.time_ms() + backoff;
	backoff = std::min<Millis>(30000, backoff * 2);
}

void CloudClient::update(Runtime &rt)
{
	if (!rt.network_ready()) {
		if (!asleep) {
			reset();
			asleep = true;
		}
		return;
	}
	asleep = false;
	update_identity(rt);
	if (blocked) {
		return;
	}
	while (const auto reply = results.try_pop()) {
		if (reply->epoch != epoch.load()) {
			continue;
		}
		if (reply->outcome != Outcome::accepted) {
			if (reply->outcome == Outcome::rejected) {
				++rejected;
				if (reply->kind == CloudKind::upload) {
					continue; // 交给已有的 3 秒 ACK 超时和重试逻辑。
				}
			}
			offline(rt);
			continue;
		}
		if ((reply->kind == CloudKind::login && !rt.login()) ||
		    (reply->kind == CloudKind::upload && !rt.ack(reply->sequence))) {
			++rejected;
			continue;
		}
		if (candidate && reply->kind == CloudKind::login) {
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
void CloudClient::flush(Runtime &rt)
{
	auto request = rt.take_request();
	if (!request || !rt.network_ready() || blocked || (candidate && request->kind != CloudKind::login)) {
		return;
	}
	if (!jobs.push({Action::send, epoch.load(), candidate ? candidate : active, std::move(request)})) {
		offline(rt);
	}
}

std::string CloudClient::certificate_status() const
{
	const auto now = std::time(nullptr);
	const auto left = active->valid(now) ? active->expires - now : 0;
	const auto state = !left ? "INVALID" : (left <= 30 * 86400 ? "EXPIRING" : "VALID");
	return std::string("CERT state=") + state + " seconds_left=" + std::to_string(left) +
	       " generation=" + std::to_string(generation) + " reload=" + std::string(reload_state) +
	       " failures=" + std::to_string(reload_failures);
}

std::string CloudClient::status() const
{
	return std::string("CLOUD transport=") + (cfg.protocol == Protocol::https ? "https" : "mqtts") +
		" confirmed=" + std::to_string(confirmed) + " rejected=" + std::to_string(rejected) +
		" failures=" + std::to_string(failures);
}
}
