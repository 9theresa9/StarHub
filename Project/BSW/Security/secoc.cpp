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

Bytes SecOC::authenticated(std::uint16_t id, View message) const
{
	Bytes input;
	input.reserve(2 + message.size() + challenge.size());
	append_be(input, id, 2);
	input.insert(input.end(), challenge.begin(), challenge.end());
	input.insert(input.end(), message.begin(), message.end());
	return input;
}

bool SecOC::verify(const Key &key, std::uint16_t id, View secured) const
{
	if (secured.size() < tag_size) {
		return false;
	}
	const auto input = authenticated(id, secured.first(secured.size() - tag_size));
	return crypto_auth_verify(secured.last(tag_size).data(), input.data(), input.size(), key.data()) == 0;
}

void SecOC::sign(const Key &key, std::uint16_t id, Bytes &message) const
{
	const auto input = authenticated(id, message);
	const auto offset = message.size();
	message.resize(offset + tag_size);
	if (crypto_auth(message.data() + offset, input.data(), input.size(), key.data()) != 0) {
		throw std::runtime_error("SecOC authentication failed");
	}
}
}
