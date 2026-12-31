#pragma once
#include <cstddef>
#include <sys/prctl.h>

namespace cp::host {
/** @brief 在线程入口设置可从 /proc 或调试器读取的名称，不改变调度策略。
 * @param[in] name 含终止符最多十六字节的静态字符串
 * @note 命名失败不影响实时路径及后台任务的执行。
 */
template<std::size_t N>
void name_thread(const char (&name)[N]) noexcept
{
	static_assert(N <= 16);
	(void)prctl(PR_SET_NAME, name, 0UL, 0UL, 0UL);
}
}
