#include "BSW/Security/csm.hpp"
#include <stdexcept>

#if __has_include(<sodium.h>)
#include <sodium.h>
#else
// 仅安装运行库时使用 libsodium.so.23 的公开 C ABI。
extern "C" {
int sodium_init(void);
void sodium_memzero(void *, size_t);
void randombytes_buf(void *, size_t);
int crypto_generichash(unsigned char *, size_t, const unsigned char *, unsigned long long,
		       const unsigned char *, size_t);
int crypto_secretbox_easy(unsigned char *, const unsigned char *, unsigned long long,
			  const unsigned char *, const unsigned char *);
int crypto_secretbox_open_easy(unsigned char *, const unsigned char *, unsigned long long,
			       const unsigned char *, const unsigned char *);
int crypto_sign_verify_detached(const unsigned char *, const unsigned char *, unsigned long long,
				const unsigned char *);
}
#endif

namespace cp::bsw {
static const unsigned char *bytes(std::string_view s)
{
	return reinterpret_cast<const unsigned char *>(s.data());
}

void crypto_init()
{
	if (sodium_init() < 0) {
		throw std::runtime_error("crypto initialization failed");
	}
}

Key::~Key()
{
	sodium_memzero(value.data(), value.size());
}

static std::string digest(std::string_view data)
{
	std::string hash(32, 0);
	if (crypto_generichash(reinterpret_cast<unsigned char *>(hash.data()), hash.size(),
			       bytes(data), data.size(), nullptr, 0) != 0) {
		throw std::runtime_error("digest failed");
	}
	return hash;
}

/** @brief 台架无密钥快照仅检测损坏。加密块固定使用独立随机 nonce。 */
std::string protect(std::string_view data, const Key *key)
{
	if (!key) {
		return "NCU0" + digest(data) + std::string(data);
	}
	std::string block("NCU1");
	block.resize(4 + 24 + 16 + data.size());
	auto nonce = reinterpret_cast<unsigned char *>(block.data() + 4);
	randombytes_buf(nonce, 24);
	if (crypto_secretbox_easy(nonce + 24, bytes(data), data.size(), nonce, key->data()) != 0) {
		throw std::runtime_error("checkpoint encryption failed");
	}
	return block;
}

std::string unprotect(std::string_view block, const Key *key)
{
	if (key && block.starts_with("NCU1") && block.size() >= 44) {
		std::string plain(block.size() - 44, 0);
		if (crypto_secretbox_open_easy(reinterpret_cast<unsigned char *>(plain.data()),
		    bytes(block) + 28, block.size() - 28, bytes(block) + 4, key->data()) == 0) {
			return plain;
		}
	} else if (!key && block.starts_with("NCU0") && block.size() >= 36 &&
		   digest(block.substr(36)) == block.substr(4, 32)) {
		return std::string(block.substr(36));
	}
	throw std::runtime_error("invalid or unauthenticated checkpoint");
}

bool verify(std::string_view image, std::string_view signature, std::string_view public_key)
{
	return !image.empty() && signature.size() == 64 && public_key.size() == 32 &&
	       crypto_sign_verify_detached(bytes(signature), bytes(image), image.size(), bytes(public_key)) == 0;
}
}
