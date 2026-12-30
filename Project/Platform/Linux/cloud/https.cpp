#include "Platform/Linux/communication/transport.hpp"
#include <curl/curl.h>
#include <stdexcept>

namespace cp::host {
namespace {
class Https final : public Transport {
	std::unique_ptr<curl_slist, decltype(&curl_slist_free_all)> headers{
		curl_slist_append(nullptr, "Content-Type: text/plain; charset=us-ascii"), curl_slist_free_all};
	std::string reply;
	std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> handle{curl_easy_init(), curl_easy_cleanup};

	static std::size_t receive(char *data, std::size_t size, std::size_t count, void *context)
	{
		auto &body = *static_cast<std::string *>(context);
		if (size != 1 || count > 256 - body.size()) {
			return 0;
		}
		body.append(data, count);
		return count;
	}

	template<class T>
	void option(CURLoption name, T value)
	{
		if (curl_easy_setopt(handle.get(), name, value) != CURLE_OK) {
			throw std::runtime_error("cannot configure HTTPS");
		}
	}

public:
	explicit Https(const CommunicationConfig &cfg)
	{
		if (!handle || !headers) {
			throw std::runtime_error("cannot initialize HTTPS");
		}
		reply.reserve(256);
		const auto url = "https://" + cfg.host + ":" + std::to_string(cfg.port) +
			"/v1/devices/" + cfg.device + "/events";
		option(CURLOPT_URL, url.c_str());
		option(CURLOPT_HTTPHEADER, headers.get());
		option(CURLOPT_PROTOCOLS_STR, "https");
		option(CURLOPT_PROXY, "");
		option(CURLOPT_FOLLOWLOCATION, 0L);
		option(CURLOPT_NOSIGNAL, 1L);
		option(CURLOPT_SSL_VERIFYPEER, 1L);
		option(CURLOPT_SSL_VERIFYHOST, 2L);
		option(CURLOPT_SSLVERSION, static_cast<long>(CURL_SSLVERSION_TLSv1_2));
		option(CURLOPT_CAINFO, cfg.ca.c_str());
		option(CURLOPT_SSLCERT, cfg.certificate.c_str());
		option(CURLOPT_SSLKEY, cfg.private_key.c_str());
		option(CURLOPT_CONNECTTIMEOUT_MS, 1200L);
		option(CURLOPT_TIMEOUT_MS, 2200L);
		option(CURLOPT_WRITEFUNCTION, &receive);
		option(CURLOPT_WRITEDATA, &reply);
	}

	Outcome exchange(const Exchange &message) override
	{
		reply.clear();
		option(CURLOPT_POSTFIELDS, message.request.c_str());
		option(CURLOPT_POSTFIELDSIZE, static_cast<long>(message.request.size()));
		long status = 0;
		if (curl_easy_perform(handle.get()) != CURLE_OK ||
		    curl_easy_getinfo(handle.get(), CURLINFO_RESPONSE_CODE, &status) != CURLE_OK ||
		    status != 200) {
			return Outcome::failed;
		}
		return message.matches(reply) ? Outcome::accepted : Outcome::rejected;
	}
};
}

std::unique_ptr<Transport> make_https(const CommunicationConfig &config)
{
	return std::make_unique<Https>(config);
}
}
