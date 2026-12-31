#include "Platform/Linux/os/maintenance.hpp"
#include "Platform/Linux/os/thread.hpp"
#include "Platform/Linux/os/settings.hpp"
#include "Platform/Linux/os/supervision.hpp"
#include "Platform/Linux/storage/files.hpp"
#include "Platform/Linux/storage/route_store.hpp"
#include "Platform/Linux/storage/image.hpp"
#include <new>
#include <stdexcept>

namespace cp::host {
/** @brief 在设置主线程调度优先级之前启动维护线程。
 * @param[in] config 生命周期覆盖后台任务的启动配置
 */
Maintenance::Maintenance(const Settings &config) : settings(config), worker([this] { run(); })
{
}

/** @brief 关闭入口，成员析构按逆序先等待工作线程。 */
Maintenance::~Maintenance()
{
	requests.close();
}

/** @brief 把旧规则节点交还维护线程，释放操作不产生控制回复。
 * @param[in] plan 切换后由事件线程交出的独占资源
 */
void Maintenance::retire(Retired plan)
{
	if (!requests.push(std::move(plan))) {
		throw std::runtime_error("route retirement queue exhausted");
	}
}

/** @brief 执行文件读取、校验和旧表回收，状态迁移留在事件线程。
 * @note 两个请求来源各自等待完成后才能再次入队，结果槽与请求上限相同。
 */
void Maintenance::run()
{
	name_thread("sh-maintain");
	while (const auto job = requests.pop()) {
		const auto *task = std::get_if<Task>(&*job);
		if (!task) {
			continue;
		}
		auto result = std::make_unique<MaintenanceResult>();
		result->task = *task;
		if (*task == Task::image) {
			result->verified = settings.firmware && signed_image(*settings.firmware);
		} else if (*task == Task::routes) {
			if (settings.route_store) {
				try {
					result->routes = settings.route_store->commit(settings.isotp);
					result->reload = result->routes ? ReloadStatus::applied : ReloadStatus::incompatible;
				} catch (const std::invalid_argument &) {
					result->reload = ReloadStatus::invalid;
				} catch (const std::bad_alloc &) {
					result->reload = ReloadStatus::exhausted;
				} catch (const std::exception &) {
					result->reload = ReloadStatus::io;
				}
				// 重命名后目录同步失败时退出，禁止带着与磁盘分歧的配置继续接收。
				result->uncertain = settings.route_store->uncertain();
			}
		} else if (*task == Task::resources) {
			result->resources = resources(settings.phc);
		} else if (!settings.ethernet.secret.empty()) {
			try {
				auto key = std::make_unique<bsw::Key>();
				load_secret(settings.ethernet.secret.c_str(), key->bytes());
				result->key = std::move(key);
			} catch (const std::runtime_error &) {
				// 空候选值拒绝本次重载，活动密钥不变。
			}
		}
		if (!results.push(std::move(result))) {
			overflow = true;
			return;
		}
	}
}

/** @brief 周期任务非阻塞取回一份完成结果。
 * @return 没有结果时返回空指针
 */
std::unique_ptr<MaintenanceResult> Maintenance::take()
{
	if (overflow) {
		throw std::runtime_error("maintenance completion queue exhausted");
	}
	return results.try_pop().value_or(nullptr);
}
}
