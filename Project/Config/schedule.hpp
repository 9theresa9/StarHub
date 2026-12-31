#pragma once
#include <chrono>

namespace cp::config {
/** @brief Linux 台架调度参数，均使用单调时钟。 */
inline constexpr unsigned frame_batch = 8;
inline constexpr auto frame_budget = std::chrono::microseconds(200);
inline constexpr auto tick = std::chrono::milliseconds(50);
inline constexpr auto stop_budget = std::chrono::milliseconds(8000);
inline constexpr auto storage_timeout = std::chrono::seconds(2);
}
