#include "Platform/Linux/communication/transport.hpp"
#include <chrono>
#include <condition_variable>
#include <mosquitto.h>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string_view>

namespace cp::host {
namespace {
class Mqtt final : public Transport {
	std::unique_ptr<mosquitto, decltype(&mosquitto_destroy)> client;
	std::string publish_topic, reply_topic;
	std::mutex mutex;
	std::condition_variable changed;
	bool ready = false, failed = false;
	const Exchange *pending = nullptr;
	std::optional<Outcome> result;

	static void connected(mosquitto *mosq, void *context, int rc)
	{
		auto &self = *static_cast<Mqtt *>(context);
		if (rc || mosquitto_subscribe(mosq, nullptr, self.reply_topic.c_str(), 1) != MOSQ_ERR_SUCCESS) {
			self.fail();
		}
	}

	static void subscribed(mosquitto *, void *context, int, int count, const int *qos)
	{
		auto &self = *static_cast<Mqtt *>(context);
		std::lock_guard lock(self.mutex);
		self.ready = count == 1 && qos && qos[0] == 1;
		if (!self.ready) {
			self.failed = true;
		}
		self.changed.notify_one();
	}

	static void received(mosquitto *, void *context, const mosquitto_message *msg)
	{
		auto &self = *static_cast<Mqtt *>(context);
		std::lock_guard lock(self.mutex);
		if (!self.pending || self.result || !msg || msg->retain || msg->qos != 1 ||
		    !msg->topic || msg->topic != self.reply_topic || !msg->payload ||
		    msg->payloadlen <= 0 || msg->payloadlen > 256) {
			return;
		}
		const std::string_view body(static_cast<const char *>(msg->payload),
					    static_cast<std::size_t>(msg->payloadlen));
		if (self.pending->matches(body)) {
			self.result = Outcome::accepted;
			self.changed.notify_one();
		}
	}

	void fail()
	{
		std::lock_guard lock(mutex);
		failed = true;
		changed.notify_one();
	}

public:
	explicit Mqtt(const CommunicationConfig &cfg)
		: client(mosquitto_new(cfg.device.c_str(), true, this), mosquitto_destroy),
		  publish_topic("ncu/v1/" + cfg.device + "/events"), reply_topic("ncu/v1/" + cfg.device + "/ack")
	{
		auto *raw = client.get();
		if (!raw || mosquitto_tls_set(raw, cfg.ca.c_str(), nullptr, cfg.certificate.c_str(),
					     cfg.private_key.c_str(), nullptr) ||
		    mosquitto_tls_opts_set(raw, 1, "tlsv1.2", nullptr) || mosquitto_tls_insecure_set(raw, false)) {
			throw std::runtime_error("cannot configure MQTTS");
		}
		mosquitto_connect_callback_set(raw, connected);
		mosquitto_subscribe_callback_set(raw, subscribed);
		mosquitto_message_callback_set(raw, received);
		mosquitto_disconnect_callback_set(raw, [](mosquitto *, void *context, int) {
			static_cast<Mqtt *>(context)->fail();
		});
		if (mosquitto_connect_async(raw, cfg.host.c_str(), cfg.port, 30) || mosquitto_loop_start(raw)) {
			throw std::runtime_error("cannot connect MQTTS");
		}
	}

	~Mqtt() override
	{
		mosquitto_disconnect(client.get());
		mosquitto_loop_stop(client.get(), false);
	}

	Outcome exchange(const Exchange &message) override
	{
		const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(2200);
		std::unique_lock lock(mutex);
		if (!changed.wait_until(lock, deadline, [&] { return ready || failed; }) || failed) {
			return Outcome::failed;
		}
		result.reset();
		pending = &message;
		lock.unlock();
		const auto rc = mosquitto_publish(client.get(), nullptr, publish_topic.c_str(),
			static_cast<int>(message.request.size()), message.request.data(), 1, false);
		lock.lock();
		if (!rc) {
			changed.wait_until(lock, deadline, [&] { return result.has_value() || failed; });
		}
		pending = nullptr;
		return failed || rc ? Outcome::failed : result.value_or(Outcome::rejected);
	}
};
}

std::unique_ptr<Transport> make_mqtt(const CommunicationConfig &config)
{
	return std::make_unique<Mqtt>(config);
}
}
