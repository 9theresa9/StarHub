# 服务器本地构建与正式 CI 验收

**允许在服务器本地配置 CMake、编译、运行测试和执行基于编译器的检查（含语法检查）。** 本地验证用于开发和排错。正式 CI 验收以目标提交的 GitHub Actions [Linux NCU](.github/workflows/linux.yml) 结果为准。已有产物的下载与校验见 [README 快速开始](README.md#快速开始)。

## 仓库与分层

StarHub 使用 C++20，采用手写 AUTOSAR Classic 风格分层。先读 [工程分层](docs/architecture/project-layout.md)、[通用端口](docs/architecture/ports.md) 和 [协作说明](agent.md)。从调用方、入口和消费者核对行为，再选择修改位置。

- [main.cpp](main.cpp) 调用 `cp::system::run()`。`Project/System` 按目标装配 `gateway_core`、`gateway_sample` 和 `tbox`。在 [顶层清单](CMakeLists.txt) 与 [模块清单](Project/CMakeLists.txt) 中为每个 Project 实现文件登记唯一归属。
- `Project/Application/<name>_service/` 使用同名头文件和实现。服务只依赖本服务及 `RTE/ports.hpp`，由 RTE 分发事件、调度 runnable，禁止跨服务直连或由应用访问 Linux 设备。
- `Project/BSW` 处理通信、诊断、安全、系统服务与存储契约。`Project/Config` 管理车型、诊断映射、网络和周期。`Project/Platform/Linux` 管理驱动、系统调用、线程和文件。遵循 [依赖检查](tests/architecture/check_layers.py) 中的允许列表与最小核心边界。
- 扩展设备和后端时优先使用 `FramePort`、`Transport::exchange`、`DeviceInput::Driver`、`CheckpointPort`。保持未授权路由默认拒绝，信号采集不授予转发权限。不要为 BLE 或云端复制会话逻辑。

## Seele 编码与审查

遵循 `~/.codex/skills/seele-personal-context/SKILL.md` 和所在模块风格。保留已有改动，避免批量重排无关文件。

- 使用描述性名称，优先普通函数。文件私有辅助函数限定在实现文件内。项目 C++ 使用制表符缩进，函数左花括号另起一行，条件分支使用同行左花括号，单条语句也加大括号。
- `case` 和 `default` 比 `switch` 多缩进一级，标签独占一行，独立分支的左花括号另起一行，分支间留空行。保留共用标签和贯穿语义。
- 用中文 Doxygen 说明函数契约，按需要写明 `@brief`、`@param[in]`、`@param[out]`、`@param[in,out]`、`@return`、单位和调用上下文。重点说明时序、所有权和错误恢复。
- 区分逐条事件与可合并状态。明确句柄、锁、队列及缓冲区的所有者、容量、满载策略和释放顺序。阻塞 I/O 与事件循环分离，成功回执遵守持久化边界。

## 本地检查与正式验收

从仓库根目录运行纯脚本检查。对新增未跟踪文件另查空白和链接，普通 Git 差异不会包含它们。

```sh
python3 -B tests/architecture/check_layers.py
python3 -B tests/architecture/check_conventions.py
git diff --check
```

分层脚本检查依赖、源文件登记和核心隔离。规范脚本只检查指定范围内的函数注释及分支格式，仍需人工检查契约语义。配置或工具改动可再运行 `python3 -B tests/unit/test_generator.py` 和 `python3 -B tests/unit/test_tools.py`。

为行为变更补充 `tests/unit/` 或 `tests/integration/` 用例，合成输入放在 `tests/fixtures/`。正式结果以目标 SHA 的 Linux NCU 为准，分别核对 host、sanitizers、vcan、quality 与产物。记录运行链接、输入、预期、实际结果和未验证项，见[验证记录](docs/verification/review.md)。合成回放和虚拟网络数据不能作为实车或硬实时结论。

## PR 合并与清理

审查无未解决问题且最终提交的 Linux NCU 全部通过后，锁定已验证的提交合并 PR。合并后立即将本地 `main` 快进到 `origin/main`，核对提交一致后移除本次 PR 的临时 worktree 并删除已合并的本地源分支，只保留最新的 `main`。按[贡献指南](CONTRIBUTING.md#合并后同步与清理)处理未保存的改动或分支分歧。
