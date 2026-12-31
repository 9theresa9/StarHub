<h1 align="center">StarHub · Linux 车载网关</h1>

<p align="center"><b>从一帧 CAN 报文出发，在 Linux 上观察网关如何转发、解析和上报车辆数据。</b></p>
<p align="center"><code>C++20</code> · <code>SocketCAN</code> · <code>AUTOSAR Classic 风格</code> · Linux x86_64</p>
<p align="center"><a href="#用途">用途</a> · <a href="#功能">功能</a> · <a href="#运行方式">运行方式</a> · <a href="#快速开始">快速开始</a> · <a href="docs/README.md">开发与验证</a></p>

> **开发中** · 可以用合成车型离线回放，也可以接入 Linux 虚拟总线。以下示例已用 [f100865 的 GitHub 程序包](https://github.com/9theresa9/StarHub/actions/runs/52765650807) 验证。实车适配和最坏时延仍待验证。

## 用途

同一条总线上收到三帧报文，为什么只转发两帧，车速却只更新一次？在终端里回放 [demo.in](tests/fixtures/demo.in)，就能对照输入、转发结果和信号值，再看一次上报超时后，网关如何用原序号重试。整个实验无需车辆、CAN 适配器或云服务器。

## 功能

| ① 你做的操作 → | ② StarHub 的处理 → | ③ 你能看到的结果 |
| :--- | :--- | :--- |
| 输入 `CAN A 123#0102` | 检查转发白名单，按合成车型解析车速 | B 口输出 `TX B 123#0102`，`speed=513` 表示 5.13 km/h |
| 把 ID 换成 `124`，保持数据不变 | 找不到匹配的转发规则 | B 口没有新报文，`unmatched` 增加 1 |
| 登录后用 `TICK 3000` 推进时间，再输入 `ACK 1` | 超时后重发队头记录，收到对应回执后出队 | 两次 `UPLOAD` 使用同一序号，最后 `acked=1`、`depth=0` |
| 回放 [诊断脚本](tests/fixtures/diagnostics.in) | 处理 UDS 请求，记录故障和冻结帧 | 可对照请求与应答查看诊断状态 |

## 运行方式

**离线回放**是默认模式。`tbox` 从标准输入逐行读取命令，`gateway` 是它的兼容入口。`TICK` 控制虚拟时间，便于重复观察超时、重试和休眠。

**在线台架**通过 [SocketCAN 和 ISO-TP](docs/interfaces/supervision.md) 接入虚拟总线，也可单独运行[车载以太网实验](docs/interfaces/ethernet.md)，学习 VLAN、SOME/IP-SD 和 DoIP。[CAN 记录仪](docs/interfaces/recorder.md)独立采集报文，不要求先导入 DBC。

**产品通信**可选择 HTTPS、MQTTS 或 BLE GATT。三种通道共用[登录、心跳、上报和回执逻辑](docs/interfaces/communication.md)。外部通信、记录仪和下行命令默认关闭。

项目采用手写的 AUTOSAR Classic 风格分层。Linux 提供设备、线程与调度能力。当前示例用于学习和台架验证，尚未完成 AUTOSAR 一致性或量产认证。

## 快速开始

在 Ubuntu 24.04 x86_64 上安装并登录 GitHub CLI。项目只在 [GitHub Actions](https://github.com/9theresa9/StarHub/actions/workflows/linux.yml) 编译。以下命令从仓库根目录下载现成程序包，校验文件和提交号后运行。

```sh
set -e
RUN_ID=52765650807
SHA=$(gh run view "$RUN_ID" --repo 9theresa9/StarHub --json headSha --jq .headSha)
mkdir -p dist
gh run download "$RUN_ID" --repo 9theresa9/StarHub --name "ncu-linux-x86_64-$SHA" --dir dist
(cd dist && sha256sum -c SHA256SUMS && tar -xzf ncu-linux-x86_64.tar.gz && test "$(cat REVISION)" = "$SHA") &&
  ./dist/tbox < tests/fixtures/demo.in
```

请使用空的 `dist` 目录。程序包保留 14 天，过期后可将 `RUN_ID` 换成有可下载产物的 Linux NCU 运行编号。程序依赖 libsodium、libsystemd、libcurl、libmosquitto、zlib 和 OpenSSL。

1. 看 `TX B`。只有 `123` 和 `125` 发往 B 口，`124` 被过滤。
2. 看 `UPLOAD`。第一次是 `seq=1 retry=0`，三秒后出现 `seq=1 retry=1`。
3. 看最后的 `STATUS`。`rx=3 tx=2 unmatched=1 collected=1` 分别对应接收、转发、未匹配和信号采集。
4. 想单独看车速，在超时前读取状态即可。

```sh
printf 'CAN A 123#0102\nSTATUS\n' | ./dist/tbox
```

源码导航 · [启动装配](Project/System/ecum.cpp) · [帧路由](Project/BSW/Communication/pdur.cpp) · [信号解析](Project/BSW/Communication/com.cpp) · [运行时](Project/RTE/runtime.cpp) · [统一通信](Project/Platform/Linux/communication/client.cpp) · [工程分层](docs/architecture/project-layout.md) · [验证记录](docs/verification/review.md)
