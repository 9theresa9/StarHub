#pragma once
#include "Platform/Linux/os/fd.hpp"
#include "RTE/ports.hpp"
#include <array>
#include <atomic>
#include <optional>

namespace cp::host {
/** @brief 单写者共享页，控制连接仅接收只读副本。版本一只发布计数。 */
class Monitor {
	using Word = std::atomic<std::uint64_t>;
	static_assert(Word::is_always_lock_free && sizeof(Word) == 8);
	using Page = std::array<Word, 12>;
	std::optional<Fd> reader;
	Page *page = nullptr;
public:
	Monitor();
	~Monitor();
	Monitor(const Monitor &) = delete;
	Monitor &operator=(const Monitor &) = delete;
	void publish(Millis now, const GatewayCounts &counts);
	bool share(int peer) const;
};
}
