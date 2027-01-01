#pragma once
#include "BSW/Communication/types.hpp"
#include "BSW/Communication/catalog.hpp"
#include <string>
#include <vector>

namespace cp::bsw {
/** @brief 启动时加载的只读采集矩阵。原始量、替代值和有效性分开保存。 */
class Database {
	struct Entry {
		std::string name, role;
		Field field;
		double factor, offset, low, high, fallback;
		Millis timeout, until = 0;
		double value = 0;
		bool valid = false;
	};
	struct Message {
		unsigned length = 0;
		bool fd = false;
		std::vector<Entry> fields;
	};
	std::map<unsigned, Message> messages;
	SignalMask roles{};
	Database() = default;
	void validate();
public:
	static Database from_dbc(std::string_view data, FrameNames &frames);
	explicit Database(std::string_view data);
	Collection receive(const Frame &frame, Millis now);
	std::string query(std::string_view name, Millis now, bool online = true) const;
	void invalidate();
	const SignalMask &bindings() const { return roles; }
};
}
