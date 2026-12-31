#include "Platform/Linux/storage/writer.hpp"
#include <cassert>
#include <semaphore>
#include <stdexcept>
#include <sys/epoll.h>
#include <vector>

namespace {
/** @brief 用信号量控制后端进度，主线程不读取工作线程的中间状态。 */
struct Backend final : cp::bsw::CheckpointPort {
	std::string pending;
	mutable std::binary_semaphore started{0}, release{0};
	const std::thread::id owner = std::this_thread::get_id();
	mutable std::vector<std::string> saved;
	bool enabled() const override { return true; }
	bool dirty() const override { return !pending.empty(); }
	std::string capture() override { return std::exchange(pending, std::string{}); }
	void persist(const std::string &snapshot) const override
	{
		assert(std::this_thread::get_id() != owner);
		if (snapshot == "error") {
			throw std::runtime_error("disk");
		}
		if (snapshot == "one") {
			started.release();
			release.acquire();
		}
		saved.push_back(snapshot);
	}
};
}

/** @brief 复现慢盘、合并、关闭排空和提交失败，禁止提前确认。
 * @return 断言通过时返回零
 */
int main()
{
	using namespace cp::host;
	Fd ep(epoll_create1(EPOLL_CLOEXEC));
	Backend backend;
	{
		CheckpointWriter writer(ep.get(), backend);
		backend.pending = "one";
		assert(writer.submit() == 1);
		backend.started.acquire();
		for (unsigned i = 0; i < 10000; ++i) {
			backend.pending = std::to_string(i);
			assert(writer.submit() == 2 && writer.committed() == 0);
		}
		assert(writer.status().find("storage_peak=2") != std::string::npos);
		backend.release.release();
		writer.finish();
		assert(writer.committed() == 2);
		assert(backend.saved == std::vector<std::string>({"one", "9999"}));
	}
	CheckpointWriter writer(ep.get(), backend);
	backend.pending = "error";
	assert(writer.submit() == 1);
	try {
		writer.finish();
		assert(false);
	} catch (const std::runtime_error &) {
		assert(writer.committed() == 0);
	}
	return 0;
}
