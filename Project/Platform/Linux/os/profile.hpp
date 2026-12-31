#pragma once
#include <functional>
#include <map>
#include <optional>
#include <string>

namespace cp::host {
/** @brief 仅用于进程装配，未消费的文件项在启动前统一拒绝。 */
class Profile {
	struct Field {
		std::string value;
		bool used = false;
	};
	std::map<std::string, Field, std::less<>> fields;
public:
	Profile();
	std::optional<std::string> operator()(const char *name);
	std::map<char, std::string> signal_files();
	void finish() const;
};
}
