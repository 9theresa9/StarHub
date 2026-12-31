# 参与 StarHub 开发

服务器本地允许配置 CMake、编译、运行测试和执行基于编译器的检查（含语法检查）。可按[构建组合](docs/architecture/gateway-template.md#构建组合)选择目标，也可使用[已核验的 CI 产物](README.md#快速开始)。正式 CI 验收以目标提交的 GitHub Actions [Linux NCU](.github/workflows/linux.yml) 结果为准。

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

## 合并后同步与清理

审查问题全部解决且最终提交的 Linux NCU 全部通过后，使用 `--match-head-commit` 指定已验证的完整 SHA 合并 PR。

1. 合并后立即在检出 `main` 的工作区检查 `git status --short`，确认干净后执行 `git fetch origin --prune` 和 `git merge --ff-only origin/main`。核对 `git rev-parse main origin/main` 输出的两个提交号一致。
2. 用 `git worktree list` 确认本次 PR 的临时目录和源分支。确认临时 worktree 无未保存的改动后，从主工作区用 `git worktree remove <临时目录>` 移除它。
3. 确认源分支已合并后，用 `git branch -d <源分支>` 删除仍存在的本地源分支，只保留最新的 `main`。

遇到未保存的改动、无法快进或不能确认合并状态时，保留现场并报告原因，禁止强制覆盖或删除。
