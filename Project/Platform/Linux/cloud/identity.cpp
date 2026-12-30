#include "Platform/Linux/cloud/config.hpp"
#include <memory>
#include <openssl/ssl.h>
#include <stdexcept>
#include <string_view>
#include <sys/stat.h>
#include <unistd.h>

namespace cp::host {
static void validate_file(const std::string &path, bool secret)
{
	struct stat st{};
	if (path.empty() || path.front() != '/' || lstat(path.c_str(), &st) ||
	    !S_ISREG(st.st_mode) || st.st_size < 1 || st.st_size > 1048576 ||
	    (st.st_mode & 022) || (st.st_uid != geteuid() && st.st_uid != 0) ||
	    (secret && (st.st_uid != geteuid() || (st.st_mode & 077) || st.st_nlink != 1))) {
		throw std::runtime_error("invalid TLS file or permissions");
	}
}

/** @brief 台架证书约定为唯一 CN 绑定设备号。拒绝交互式密码提示、失效证书与错配私钥。 */
void validate_credentials(const CloudConfig &config)
{
	validate_file(config.ca, false);
	validate_file(config.certificate, false);
	validate_file(config.private_key, true);
	std::unique_ptr<SSL_CTX, decltype(&SSL_CTX_free)> ctx(SSL_CTX_new(TLS_client_method()), SSL_CTX_free);
	if (!ctx) {
		throw std::runtime_error("cannot initialize TLS");
	}
	SSL_CTX_set_default_passwd_cb(ctx.get(), [](char *, int, int, void *) { return 0; });
	if (SSL_CTX_load_verify_locations(ctx.get(), config.ca.c_str(), nullptr) != 1 ||
	    SSL_CTX_use_certificate_chain_file(ctx.get(), config.certificate.c_str()) != 1 ||
	    SSL_CTX_use_PrivateKey_file(ctx.get(), config.private_key.c_str(), SSL_FILETYPE_PEM) != 1 ||
	    SSL_CTX_check_private_key(ctx.get()) != 1) {
		throw std::runtime_error("invalid cloud credentials");
	}
	auto *cert = SSL_CTX_get0_certificate(ctx.get());
	if (!cert || X509_cmp_current_time(X509_get0_notBefore(cert)) >= 0 ||
	    X509_cmp_current_time(X509_get0_notAfter(cert)) <= 0) {
		throw std::runtime_error("client certificate is not current");
	}
	auto *subject = X509_get_subject_name(cert);
	const int index = X509_NAME_get_index_by_NID(subject, NID_commonName, -1);
	if (index < 0 || X509_NAME_get_index_by_NID(subject, NID_commonName, index) >= 0) {
		throw std::runtime_error("expected a single device common name");
	}
	const auto *cn = X509_NAME_ENTRY_get_data(X509_NAME_get_entry(subject, index));
	const auto *bytes = reinterpret_cast<const char *>(ASN1_STRING_get0_data(cn));
	if (!bytes || std::string_view(bytes, static_cast<std::size_t>(ASN1_STRING_length(cn))) != config.device) {
		throw std::runtime_error("client certificate does not match device");
	}
}
}
