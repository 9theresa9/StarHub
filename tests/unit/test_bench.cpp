#include "Platform/Linux/bench/replay.hpp"
#include "RTE/runtime.hpp"
#include <cassert>
#include <string_view>
#include <unistd.h>

namespace {
/** @brief 用逐条提交次数验证路由调度不会跨输入合并持久化。 */
struct Checkpoints final : cp::bsw::CheckpointPort {
	mutable unsigned commits = 0;
	bool enabled() const override { return true; }
	bool dirty() const override { return true; }
	std::string capture() override { return std::to_string(commits); }
	void persist(const std::string &snapshot) const override
	{
		assert(snapshot == std::to_string(commits));
		++commits;
	}
};
}

/** @brief 通过真实回放入口验证首帧、同刻纯路由、采样和时钟的释放次数。
 * @return 全部断言通过时返回零
 */
int main()
{
	constexpr std::string_view script =
		"CAN A 125#0102\nCAN A 125#0304\nCAN B 123#0102\nCAN A 124#0102\n"
		"CAN A 123#0102\nTICK 1\nCAN A 125#0506\nSTATUS";
	int input[2];
	assert(pipe(input) == 0);
	assert(write(input[1], script.data(), script.size()) == static_cast<ssize_t>(script.size()));
	close(input[1]);
	if (input[0] != STDIN_FILENO) {
		assert(dup2(input[0], STDIN_FILENO) == STDIN_FILENO);
		close(input[0]);
	}

	cp::bsw::NvM memory;
	cp::Runtime runtime(memory, [] { return false; });
	Checkpoints storage;
	assert(cp::host::replay(runtime, storage) == 0);
	assert(runtime.runs() == 8 && runtime.fast_runs() == 4);
	assert(runtime.time_ms() == 1 && runtime.snapshot().speed == 513);
	assert(storage.commits == 8 && runtime.drain().empty());
	return 0;
}
