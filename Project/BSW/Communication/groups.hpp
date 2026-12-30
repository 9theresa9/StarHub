#pragma once
#include <array>
#include <cstddef>
#include <string_view>

namespace cp::bsw {
enum class Group : unsigned { drive, body, energy, count };
constexpr auto group_count = static_cast<std::size_t>(Group::count);
constexpr std::array<std::string_view, group_count> group_names{"DRIVE", "BODY", "ENERGY"};

struct RoutingPolicy {
	std::array<bool, group_count> enabled{true, true, true};
	bool awake = true;
	bool forwards(Group group) const
	{
		const auto index = static_cast<std::size_t>(group);
		return awake && index < enabled.size() && enabled[index];
	}
};
}
