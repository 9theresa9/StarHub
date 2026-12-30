#pragma once
#include <array>
#include <span>
#include <string>
#include <string_view>

namespace cp::bsw {
/** @brief 密钥唯一持有者。即使外层存储构造失败，已读取的字节也在析构时清除。 */
class Key final {
	std::array<unsigned char, 32> value{};
public:
	Key() = default;
	~Key();
	Key(const Key &) = delete;
	Key &operator=(const Key &) = delete;
	std::span<unsigned char> bytes() { return value; }
	const unsigned char *data() const { return value.data(); }
};

void crypto_init();
std::string protect(std::string_view data, const Key *key);
std::string unprotect(std::string_view data, const Key *key);
bool verify(std::string_view image, std::string_view signature, std::string_view public_key);
}
