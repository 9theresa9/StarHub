#pragma once
#include "Platform/Linux/os/bounded_queue.hpp"
#include "Platform/Linux/os/fd.hpp"
#include "Platform/Linux/os/settings.hpp"
#include "BSW/Communication/types.hpp"
#include "Platform/Linux/recorder/incident.hpp"
#include <atomic>
#include <memory>
#include <linux/can.h>
#include <net/if.h>
#include <thread>

namespace cp { class Runtime; }
namespace cp::host {
/** @brief 独立旁路采集。总线线程和回放入口只提交原始帧，所有磁盘操作归写线程。 */
class Recorder {
	struct Entry {
		std::uint64_t ns = 0;
		Millis at = 0;
		Trigger trigger = Trigger::none;
		int index = 0;
		char channel = 0;
		bool tx = false, fd = false;
		canfd_frame frame{};
	};
	const RecorderConfig cfg;
	const bool live;
	Fd directory;
	Incident incident;
	std::optional<Fd> input, file;
	BoundedQueue<Entry, 8192> queue;
	std::atomic_uint64_t captured{}, written{}, dropped{}, kernel_lost{}, errors{}, rotations{};
	std::atomic_uint64_t gaps{}, reopens{}, open_errors{};
	std::atomic_bool capture_online{}, write_failed{};
	std::uint32_t overflow = 0;
	std::size_t bytes = 0;
	int last_index = -1;
	char last_name[IF_NAMESIZE]{};
	std::string archive;
	bool finished = false;
	std::jthread writer, reader;
	void bench(const bsw::Frame &frame, Millis ms, bool tx);
	void submit(Entry &entry);
	bool mark(Trigger reason, Millis time);
	void open_input();
	void disconnect_input();
	void capture(std::stop_token stop);
	bool receive();
	void store();
	bool append(const Entry &entry);
	void rotate();
public:
	static std::unique_ptr<Recorder> attach(Runtime &rt, const Settings &settings);
	Recorder(const RecorderConfig &config, bool online);
	~Recorder();
	std::string status() const;
	void finish(Millis time = 0);
};
}
