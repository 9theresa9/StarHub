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

CloudClient::CloudClient(const CloudConfig &config) : cfg(config)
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
	std::unique_ptr<Transport> channel;
	while (const auto job = jobs.pop()) {
		if (!job->request || job->epoch != epoch.load()) {
			channel.reset();
			continue;
		}
		const auto &request = *job->request;
		auto outcome = Outcome::failed;
		try {
			if (!channel) {
				validate_credentials(cfg);
				channel = cfg.protocol == Protocol::https ? make_https(cfg) : make_mqtt(cfg);
			}
			outcome = channel->exchange(encode(cfg, request));
		} catch (const std::exception &) {
			outcome = Outcome::failed;
		}
		if (outcome == Outcome::failed) {
			channel.reset();
		}
		results.push({job->epoch, request.kind, request.sequence, outcome});
	}
}

void CloudClient::reset()
{
	const auto next = ++epoch;
	jobs.push({next, std::nullopt});
}

void CloudClient::offline(Runtime &rt)
{
	++failures;
	rt.link(false);
	reset();
	next_login = rt.time_ms() + backoff;
	backoff = std::min<Millis>(30000, backoff * 2);
}

void CloudClient::update(Runtime &rt)
{
	if (!rt.awake()) {
		if (!asleep) {
			reset();
			asleep = true;
		}
		return;
	}
	asleep = false;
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
	if (request && rt.awake() && !jobs.push({epoch.load(), std::move(request)})) {
		offline(rt);
	}
}

std::string CloudClient::status() const
{
	return std::string("CLOUD transport=") + (cfg.protocol == Protocol::https ? "https" : "mqtts") +
		" confirmed=" + std::to_string(confirmed) + " rejected=" + std::to_string(rejected) +
		" failures=" + std::to_string(failures);
}
}
