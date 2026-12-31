# 参与 StarHub 开发

**仅通过 GitHub Actions 的 [Linux NCU](.github/workflows/linux.yml) 编译和正式验证。** 禁止本地编译、配置 CMake 或执行基于编译器的检查，包括仅语法检查。本地可阅读源码、运行纯脚本和[已核验的 CI 产物](README.md#快速开始)。

## 修改前

先读[仓库规范](AGENTS.md)、[工程分层](docs/architecture/project-layout.md)和[通用端口](docs/architecture/ports.md)。行为变化应附单元或集成用例，合成输入放在 `tests/fixtures/`。不要提交真实车辆数据、凭据、私钥或构建产物。漏洞请按[安全反馈说明](SECURITY.md)私下报告。

## 提交前检查

从仓库根目录运行以下纯脚本和差异检查，并单独检查未跟踪文件的格式与敏感信息。

```sh
python3 -B tests/architecture/check_conventions.py
python3 -B tests/architecture/check_layers.py
git diff --check
```

## 提交与 PR

- 提交标题使用简洁的英文祈使句，例如 `Preserve CAN replay scheduling scope`。将无关改动分开，提交前核对文件清单。
- PR 说明写清改动摘要、影响范围、验证方式和实际结果。注明是否仅做合成测试，列出未验证的硬件或实车场景。
- 正式验证请附目标提交 SHA 和 Linux NCU 运行链接。尚未运行或有跳过、失败的检查时如实标明。已有版本的通过记录只适用于该版本。
- 引入依赖时同步更新[第三方声明](THIRD_PARTY_NOTICES.md)，注明使用范围和许可依据。
