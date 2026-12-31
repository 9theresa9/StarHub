# 服务器本地开发与正式 CI 验收

服务器本地可配置 CMake、编译、运行测试和执行基于编译器的检查。正式 CI 验收以目标提交的 GitHub Actions [Linux NCU](.github/workflows/linux.yml) 结果为准。按 [AGENTS.md](AGENTS.md) 运行提交前检查，使用远端产物时按 [README](README.md#快速开始) 校验。

## 从入口理解网关

本项目是 C++20 Linux 中央网关学习模板，按需集成 T-Box。采用手写 CP 风格分层，Linux 提供线程、调度、网络和设备访问。当前验证仅覆盖合成台架，尚未上实车。

StarHub 的自有代码和文档采用 [MIT 许可证](LICENSE)。引入或替换组件时核对[第三方声明](THIRD_PARTY_NOTICES.md)，提交与评审要求见[贡献指南](CONTRIBUTING.md)。

[main.cpp](main.cpp) 调用 `cp::system::run()`。三个可执行目标各自链接对应的装配实现。

| 目标 | 装配入口 | 学习重点 |
|---|---|---|
| `gateway_core` | [core.cpp](Project/System/core.cpp) | 从配置到多总线路由、独立信号采集和统计 |
| `tbox` | [ecum.cpp](Project/System/ecum.cpp) | RTE 调度、业务会话、持久化、诊断和记录仪 |
| `gateway_sample` | [sample.cpp](Project/System/sample.cpp) | 独立进程显式选择外设并单次采样，离线回放无需启动 |

## 扩展时先确定端口

1. 沿 [工程分层](docs/architecture/project-layout.md) 查输入的来源与消费者。车型和总线映射归 Config，驱动归 Linux 平台。实时帧通过 `FramePort` 接入，回放和实时路径共用 `GatewayPath`。`PduR` 仅按授权策略转发，`Com` 或 `Database` 独立采集。
2. 产品通过 RTE 类型化端口和 runnable 交付样本、故障与事件。HTTPS、MQTTS、BLE 适配器实现 `Transport::exchange`，会话统一处理登录、重传和确认。不要把业务状态放进驱动。
3. 用 `CheckpointPort` 分离快照生成和持久化，用 `DeviceInput::Driver` 替换外设。核对队列上限、超时、重连、失效和停机路径。区分本地投递、对端确认与落盘完成。接口与测试见[通用端口](docs/architecture/ports.md)。

## 回归与交接

- 修改前先读对应测试。用合成输入复现允许转发、未匹配拒绝、采集独立、总线离线及恢复后等待新样本。通信或存储改动还需关注断连、队列满载和持久确认顺序。
- 本地运行 [分层检查](tests/architecture/check_layers.py)、[规范检查](tests/architecture/check_conventions.py) 和 `git diff --check`。C++ 单测、集成、Sanitizer 和虚拟总线验收由 Linux NCU 执行。遵循 [Seele 编码要求](AGENTS.md#seele-编码与审查)。
- 交接时区分已验证提交与当前工作区。查看[实验路线](docs/verification/gateway-lab.md)和[验证记录](docs/verification/review.md)，注明对比版本、负载、单位和未覆盖场景。保持历史基线及生成的二进制与源码分开。

合并 PR 后立即将本地 `main` 同步到 `origin/main`。确认提交一致且工作区干净后，按[清理步骤](CONTRIBUTING.md#合并后同步与清理)移除临时 worktree、删除已合并的本地源分支，只保留最新的 `main`。
