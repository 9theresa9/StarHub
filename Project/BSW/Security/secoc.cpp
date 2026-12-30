#include "BSW/Security/secoc.hpp"
#include <sodium.h>
#include <stdexcept>

namespace cp::bsw {
static_assert(crypto_auth_BYTES == SecOC::tag_size && crypto_auth_KEYBYTES == 32);

bool KeyM::install(std::unique_ptr<Key> candidate)
{
	if (!candidate || sodium_is_zero(candidate->data(), crypto_auth_KEYBYTES) ||
	    (active && sodium_memcmp(active->data(), candidate->data(), crypto_auth_KEYBYTES) == 0)) {
		return false;
	}
	active.swap(candidate);
	++generation;
	return true;
}

SecOC::SecOC()
{
	randombytes_buf(challenge.data(), challenge.size());
}

/** @brief 分段送入 libsodium，避免拼接认证输入。密钥相关状态使用后清零。 */
void SecOC::tag(const Key &key, std::uint16_t id, View message, Buffer result) const
{
	static_assert(crypto_auth_hmacsha512256_BYTES == tag_size);
	const std::uint8_t prefix[]{static_cast<std::uint8_t>(id >> 8U), static_cast<std::uint8_t>(id)};
	crypto_auth_hmacsha512256_state state{};
	const bool ok = result.size() == tag_size &&
		crypto_auth_hmacsha512256_init(&state, key.data(), crypto_auth_KEYBYTES) == 0 &&
		crypto_auth_hmacsha512256_update(&state, prefix, sizeof(prefix)) == 0 &&
		crypto_auth_hmacsha512256_update(&state, challenge.data(), challenge.size()) == 0 &&
		crypto_auth_hmacsha512256_update(&state, message.data(), message.size()) == 0 &&
		crypto_auth_hmacsha512256_final(&state, result.data()) == 0;
	sodium_memzero(&state, sizeof(state));
	if (!ok) {
		throw std::runtime_error("SecOC authentication failed");
	}
}

bool SecOC::verify(const Key &key, std::uint16_t id, View secured) const
{
	if (secured.size() < tag_size) {
		return false;
	}
	std::array<std::uint8_t, tag_size> expected{};
	tag(key, id, secured.first(secured.size() - tag_size), expected);
	return sodium_memcmp(expected.data(), secured.last(tag_size).data(), tag_size) == 0;
}

void SecOC::sign(const Key &key, std::uint16_t id, Writer &message) const
{
	const View body = message.data();
	tag(key, id, body, message.claim(tag_size));
}
}
