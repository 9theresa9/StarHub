<h1 align="center">StarHub · Linux 车载网关</h1>

<p align="center"><b>从一帧 CAN 报文出发，在 Linux 上观察网关如何转发、解析和上报车辆数据。</b></p>
<p align="center"><code>C++20</code> · <code>SocketCAN</code> · <code>AUTOSAR Classic 风格</code> · Linux x86_64</p>
<p align="center"><a href="#用途">用途</a> · <a href="#功能">功能</a> · <a href="#运行方式">运行方式</a> · <a href="#快速开始">快速开始</a> · <a href="docs/README.md">开发与验证</a></p>

> **主线源码** · [main](https://github.com/9theresa9/StarHub/tree/main) · [Linux NCU 运行记录](https://github.com/9theresa9/StarHub/actions/workflows/linux.yml?query=branch%3Amain)
>
> **历史合成台架验证** · [d3bd4b0](https://github.com/9theresa9/StarHub/commit/d3bd4b0e8a5340198d5c198c034bf7589e582c65) 已通过 [Linux NCU 53018623080](https://github.com/9theresa9/StarHub/actions/runs/53018623080)。主机和 ASan/UBSan 各 29/29。结果只对应此提交，尚未上实车。

## 用途

同一条总线上收到三帧报文，为什么只转发两帧，车速却只更新一次？在终端里回放 [demo.in](tests/fixtures/demo.in)，就能对照输入、转发结果和信号值，再看一次上报超时后，网关如何用原序号重试。整个实验无需车辆、CAN 适配器或云服务器。

## 功能

| ① 你做的操作 → | ② StarHub 的处理 → | ③ 你能看到的结果 |
| :--- | :--- | :--- |
| 输入 `CAN A 123#0102` | 检查转发白名单，按合成车型解析车速 | B 口输出 `TX B 123#0102`，`speed=513` 表示 5.13 km/h |
| 把 ID 换成 `124`，保持数据不变 | 找不到匹配的转发规则 | B 口没有新报文，`unmatched` 增加 1 |
| 登录后用 `TICK 3000` 推进时间，再输入 `ACK 1` | 超时后重发队头记录，收到对应回执后出队 | 两次 `UPLOAD` 使用同一序号，最后 `acked=1`、`depth=0` |
| 回放 [诊断脚本](tests/fixtures/diagnostics.in) | 处理 UDS 请求，记录故障和冻结帧 | 可对照请求与应答查看诊断状态 |

从主线源码继续实验，下面的入口需要对应版本的程序和工具。

- [启动时加载 .dbc 与按报文名配置白名单](docs/interfaces/routing.md#按-dbc-报文名配置白名单)，分别验证采集和转发权限。
- [故障注入与延迟压测](docs/verification/gateway-lab.md#故障注入与转发延迟)，复现丢帧、乱序、突发和断网，查看 P95、P99 及队列水位。
- [JSON 与 Prometheus 导出](docs/interfaces/host.md#结构化监控导出)，读取通道、重试队列与 UDS 故障码。
- [自定义帧端口与白名单](docs/interfaces/gateway-extensions.md#自定义帧端口与白名单)，用 Unix 数据报运行最小网关，无需 CAN 设备。

## 运行方式

**离线回放**是默认模式。`tbox` 从标准输入逐行读取命令。`TICK` 控制虚拟时间，便于重复观察超时、重试和休眠。

**在线台架**通过 [SocketCAN 和 ISO-TP](docs/interfaces/supervision.md) 接入虚拟总线，也可单独运行[车载以太网实验](docs/interfaces/ethernet.md)，学习 VLAN、SOME/IP-SD 和 DoIP。[CAN 记录仪](docs/interfaces/recorder.md)独立采集报文，不要求先导入 DBC。

**产品通信**可选择 HTTPS、MQTTS 或 BLE GATT。三种通道共用[登录、心跳、上报和回执逻辑](docs/interfaces/communication.md)。外部通信、记录仪和下行命令默认关闭。

**构建目标**包括最小网关 `gateway_core`、完整产品 `tbox` 和独立外设采样程序 `gateway_sample`。只学路由可以从[三总线回放](docs/interfaces/routing.md)开始。迁移旧版时先看[接口变更表](docs/interfaces/migration.md)。

项目采用手写的 AUTOSAR Classic 风格分层。Linux 提供设备、线程与调度能力。当前示例用于学习和台架验证，尚未完成 AUTOSAR 一致性或量产认证。

## 快速开始

服务器本地可配置 CMake、编译、运行测试和执行基于编译器的检查。正式 CI 验收以目标提交的 GitHub Actions [Linux NCU](.github/workflows/linux.yml) 结果为准。以下命令复现历史提交 `d3bd4b0` 的 Linux x86_64 回放。体验新功能请使用对应源码构建，或[改用其他运行的产物](#改用其他运行的产物)。扩展示例只随源码提供。

在 Ubuntu 24.04 x86_64 上准备已登录的 GitHub CLI、`tar` 和 `sha256sum`。完整产品运行需要 libsodium、libsystemd、libcurl、libmosquitto、zlib 和 OpenSSL。请在仓库根目录用没有遗留 `NCU_*` 配置的终端执行。程序包解到仓库外的独立临时目录，保留已有 `dist/` 基线。

```sh
set -e
REPO=9theresa9/StarHub
RUN_ID=53018623080
SHA=d3bd4b0e8a5340198d5c198c034bf7589e582c65
BUILD_SHA=$SHA
test "$(gh run view "$RUN_ID" -R "$REPO" --json headSha --jq .headSha)" = "$SHA"
test "$(gh run view "$RUN_ID" -R "$REPO" --json conclusion --jq .conclusion)" = success
STARHUB_BIN=$(mktemp -d /tmp/starhub-bin.XXXXXXXX)
export STARHUB_BIN
gh run download "$RUN_ID" -R "$REPO" -n "ncu-linux-x86_64-$BUILD_SHA" --dir "$STARHUB_BIN"
(
  cd "$STARHUB_BIN"
  sha256sum -c SHA256SUMS
  tar -xzf ncu-linux-x86_64.tar.gz tbox gateway_core gateway_sample REVISION
  test "$(cat REVISION)" = "$BUILD_SHA"
)
printf 'STARHUB_BIN=%s\n' "$STARHUB_BIN"
"$STARHUB_BIN/tbox" < tests/fixtures/demo.in
```

后续示例沿用同一终端的 `STARHUB_BIN`。换终端时将它设为上面打印的目录。只做离线实验无需启动 `gateway_sample`。工作流设置产物保留期为 14 天，若已过期，可使用已核验的同版归档。[构建组合](docs/architecture/gateway-template.md#构建组合)列出可选传输依赖。

1. 看 `TX B`。只有 `123` 和 `125` 发往 B 口，`124` 被过滤。
2. 看 `UPLOAD`。第一次是 `seq=1 retry=0`，三秒后出现 `seq=1 retry=1`。
3. 看最后的 `STATUS`。`rx=3`、`tx=2`、`unmatched=1`、`collected=1` 分别对应接收、转发、未匹配和信号采集。
4. 想单独看车速，在超时前读取状态即可。

```sh
printf 'CAN A 123#0102\nSTATUS\n' | "$STARHUB_BIN/tbox"
```

### 改用其他运行的产物

选择成功的 Linux NCU 运行，替换 `RUN_ID` 和完整的分支提交号 `SHA`，并使用对应版本的测试样例。

- 手动运行或推送到 `main` 时，保留 `BUILD_SHA=$SHA`。
- PR 运行的 `headSha` 指向分支提交，工作流用测试合并提交命名产物并写入 `REVISION`。将 `BUILD_SHA` 设为该次运行产物名中 `ncu-linux-x86_64-` 后的完整提交号。下载前用 `gh api "repos/$REPO/git/commits/$BUILD_SHA" --jq '.parents[].sha'` 核对两个父提交，依次为该次运行的目标分支提交和 `$SHA`。

## 如何读性能结果

在 `d3bd4b0` 的 CI 同机对照中，混合 CAN 文本回放吞吐较父提交提高 46.3%。串行 SOME/IP 吞吐在 CI 下降 15.8%，本地用另一基线复测下降 0.2%。双 vCAN 时延 P99 从上轮 280 µs 升至 912 µs。宿主机和负载差异尚未排除，详见[测量口径与验证边界](docs/verification/review.md)。这些数据不能推算实车带宽或最坏时延。

源码导航 · [启动装配](Project/System/ecum.cpp) · [帧路由](Project/BSW/Communication/pdur.cpp) · [信号解析](Project/BSW/Communication/com.cpp) · [运行时](Project/RTE/runtime.cpp) · [统一通信](Project/Platform/Linux/communication/client.cpp) · [工程分层](docs/architecture/project-layout.md) · [验证记录](docs/verification/review.md)

## 开源与协作

StarHub 的自有代码和文档采用 [MIT 许可证](LICENSE)。复制或分发软件及其实质性部分时，请保留版权和许可声明。第三方组件沿用各自的许可证，详见[第三方声明](THIRD_PARTY_NOTICES.md)。

提交改动前请阅读[贡献指南](CONTRIBUTING.md)。PR 合并后立即[同步并清理](CONTRIBUTING.md#合并后同步与清理)，只保留最新的本地 `main`。发现安全问题时，请按[安全反馈说明](SECURITY.md)私下报告。
