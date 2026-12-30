#include "Platform/Linux/cloud/identity.hpp"
#include <cerrno>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/sendfile.h>
#include <memory>
#include <openssl/ssl.h>
#include <stdexcept>
#include <string_view>
#include <sys/stat.h>
#include <unistd.h>

namespace cp::host {
CredentialFile::CredentialFile(const std::string &name, bool secret)
	: snapshot(memfd_create("ncu-tls", MFD_CLOEXEC | MFD_ALLOW_SEALING))
{
	if (name.empty() || name.front() != '/') {
		throw std::runtime_error("TLS paths must be absolute");
	}
	Fd file(open(name.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK));
	struct stat st{};
	if (fstat(file.get(), &st) || !S_ISREG(st.st_mode) || st.st_size < 1 || st.st_size > 1048576 ||
	    (st.st_mode & 022) || (st.st_uid != geteuid() && st.st_uid != 0) ||
	    (secret && (st.st_uid != geteuid() || (st.st_mode & 077) || st.st_nlink != 1))) {
		throw std::runtime_error("invalid TLS file or permissions");
	}
	source = {st.st_dev, st.st_ino, st.st_ctim.tv_sec, st.st_ctim.tv_nsec};
	check(fchmod(snapshot.get(), 0400));
	auto remaining = static_cast<std::size_t>(st.st_size);
	while (remaining) {
		const auto n = sendfile(snapshot.get(), file.get(), nullptr, remaining);
		if (n < 0 && errno == EINTR) {
			continue;
		}
		if (n <= 0) {
			throw std::runtime_error("cannot copy TLS credentials");
		}
		remaining -= static_cast<std::size_t>(n);
	}
	struct stat after{};
	if (fstat(file.get(), &after) || after.st_size != st.st_size ||
	    after.st_ctim.tv_sec != source.seconds || after.st_ctim.tv_nsec != source.nanos) {
		throw std::runtime_error("TLS file changed while being read");
	}
	check(fcntl(snapshot.get(), F_ADD_SEALS, F_SEAL_WRITE | F_SEAL_GROW | F_SEAL_SHRINK | F_SEAL_SEAL));
}

std::string CredentialFile::path() const
{
	return "/proc/self/fd/" + std::to_string(snapshot.get());
}

bool Identity::same_source(const Identity &other) const
{
	return ca.same_source(other.ca) && certificate.same_source(other.certificate) && key.same_source(other.key);
}

static std::time_t utc(const ASN1_TIME *value)
{
	std::tm calendar{};
	if (ASN1_TIME_to_tm(value, &calendar) != 1) {
		throw std::runtime_error("invalid certificate date");
	}
	const auto result = timegm(&calendar);
	if (result == -1) {
		throw std::runtime_error("unsupported certificate date");
	}
	return result;
}

/** @brief 校验整套凭据，证书必须在有效期内且唯一 CN 与本机设备号一致。 */
Identity::Identity(const CommunicationConfig &source)
	: ca(source.ca, false), certificate(source.certificate, false), key(source.private_key, true),
	  transport(source)
{
	transport.ca = ca.path();
	transport.certificate = certificate.path();
	transport.private_key = key.path();
	std::unique_ptr<SSL_CTX, decltype(&SSL_CTX_free)> ctx(SSL_CTX_new(TLS_client_method()), SSL_CTX_free);
	if (!ctx) {
		throw std::runtime_error("cannot initialize TLS");
	}
	SSL_CTX_set_default_passwd_cb(ctx.get(), [](char *, int, int, void *) { return 0; });
	if (SSL_CTX_load_verify_locations(ctx.get(), transport.ca.c_str(), nullptr) != 1 ||
	    SSL_CTX_use_certificate_chain_file(ctx.get(), transport.certificate.c_str()) != 1 ||
	    SSL_CTX_use_PrivateKey_file(ctx.get(), transport.private_key.c_str(), SSL_FILETYPE_PEM) != 1 ||
	    SSL_CTX_check_private_key(ctx.get()) != 1) {
		throw std::runtime_error("invalid cloud credentials");
	}
	auto *cert = SSL_CTX_get0_certificate(ctx.get());
	if (!cert) {
		throw std::runtime_error("missing client certificate");
	}
	begins = utc(X509_get0_notBefore(cert));
	expires = utc(X509_get0_notAfter(cert));
	if (!valid(std::time(nullptr))) {
		throw std::runtime_error("client certificate is not current");
	}
	auto *subject = X509_get_subject_name(cert);
	const int index = X509_NAME_get_index_by_NID(subject, NID_commonName, -1);
	if (index < 0 || X509_NAME_get_index_by_NID(subject, NID_commonName, index) >= 0) {
		throw std::runtime_error("expected a single device common name");
	}
	const auto *cn = X509_NAME_ENTRY_get_data(X509_NAME_get_entry(subject, index));
	const auto *bytes = reinterpret_cast<const char *>(ASN1_STRING_get0_data(cn));
	if (!bytes || std::string_view(bytes, static_cast<std::size_t>(ASN1_STRING_length(cn))) != transport.device) {
		throw std::runtime_error("client certificate does not match device");
	}
}
}
