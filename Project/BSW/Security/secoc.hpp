#pragma once
#include "BSW/Communication/wire.hpp"
#include "BSW/Security/csm.hpp"
#include <memory>

namespace cp::bsw {
/** @brief 台架 KeyM 单槽。候选值验证通过后一次替换，旧密钥由 Key 析构清零。 */
class KeyM {
	std::unique_ptr<Key> active;
	std::uint64_t generation = 0;
public:
	bool install(std::unique_ptr<Key> candidate);
	std::uint64_t version() const { return generation; }
	const Key &current() const { return *active; }
};

/** @brief 每条 TCP 会话独享随机挑战。完整新鲜度参与认证，收发使用不同数据 ID。 */
class SecOC {
	std::array<std::uint8_t, 16> challenge{};
	void tag(const Key &key, std::uint16_t id, View message, Buffer result) const;
public:
	static constexpr std::size_t tag_size = 32;
	SecOC();
	View nonce() const { return challenge; }
	bool verify(const Key &key, std::uint16_t id, View secured) const;
	void sign(const Key &key, std::uint16_t id, Writer &message) const;
};
}
