# Linux 原生版本验证记录

## 当前验证结果

[Linux NCU 53018623080](https://github.com/9theresa9/StarHub/actions/runs/53018623080) 在 Ubuntu 24.04 x86_64 上完成四项任务。验证分支为 [verify/gateway-20270101](https://github.com/9theresa9/StarHub/tree/verify/gateway-20270101)，目标提交为 [d3bd4b0e8a5340198d5c198c034bf7589e582c65](https://github.com/9theresa9/StarHub/commit/d3bd4b0e8a5340198d5c198c034bf7589e582c65)。结论仅适用于该提交，不能据此判定其他分支或后续工作区通过。全部为合成数据、模拟设备、回环或虚拟网络测试，尚未上实车。

| 任务 | 本次结果 | 可核对的产物 |
|---|---|---|
| [host](https://github.com/9theresa9/StarHub/actions/runs/53018623080/job/164165993213) | 最小网关 12/12，精简产品 5/5，独立以太网 1/1，完整产品 29/29，完整套件无跳过 | `tests-host/results.xml`、`measurements-host` |
| [sanitizers](https://github.com/9theresa9/StarHub/actions/runs/53018623080/job/164165993905) | 同一完整套件开启 ASan 和 UBSan 后 29/29，无跳过 | `tests-sanitizers/results.xml` |
| [vcan](https://github.com/9theresa9/StarHub/actions/runs/53018623080/job/164165993643) | SocketCAN、ISO-TP、热插拔、记录仪、慢盘、VLAN、SOME/IP-SD 和 gPTP 观测通过 | `measurements-vcan/vcan.log`、`ethernet.log` |
| [quality](https://github.com/9theresa9/StarHub/actions/runs/53018623080/job/164165993858) | DBC 对照、Cppcheck、17 项插桩测试、模拟 BlueZ 和队列 Helgrind 通过。行覆盖率 80.4%，分支覆盖率 56.8% | `quality` 中的覆盖率、分析日志和依赖清单 |

按[快速开始](../../README.md#快速开始)获取 `ncu-linux-x86_64-<完整 SHA>`。本次压缩包 `ncu-linux-x86_64.tar.gz` 的 SHA-256 为 `18aca2676aa6dea56786da95ba22474c0a415f27ef9b7f2dde997791040c9fd5`。下载后已核对摘要和 `REVISION`，用现成程序运行最小回放、21 项产品回放和 10 项路由用例。另用固定种子 20270101 对比 `81e5535` 与 `d3bd4b0` 的 20,001 条合成输入，包含 3,714 条拒绝输入。标准输出、错误输出和退出码一致。上述本地复核与 CTest 的计数口径不同。

### 性能和未决问题

下表为同一轮 CI 中对父提交 `e009830` 和验证提交的五轮交替测量中位数。父提交已包含上轮记录仪测试与静态分析兼容性修复。每轮 CAN 文本回放 30 万帧，包含进程、解析和输出开销。

| 负载 | e009830 | d3bd4b0 | 变化 |
|---|---:|---:|---:|
| 混合回放（帧/秒） | 3,388,650 | 4,958,940 | +46.3% |
| 纯转发回放（帧/秒） | 2,463,799 | 3,552,890 | +44.2% |
| 过滤回放（帧/秒） | 4,036,440 | 6,164,549 | +52.7% |
| 串行 SOME/IP（次/秒） | 17,965.2 | 15,132.1 | -15.8% |
| 流水线 SOME/IP（次/秒） | 78,653.9 | 77,481.9 | -1.5% |

- **串行 SOME/IP** 在 GitHub CI 下降 15.8%。本地回环使用另一组已校验产物，`81e5535` 为 14,025.7 次/秒，`d3bd4b0` 为 13,995.6 次/秒，变化为 -0.2%。两组对照提交和环境不同，波动原因仍未确定。
- **双 vCAN** 在[上轮运行](https://github.com/9theresa9/StarHub/actions/runs/53004336866/job/164118148155)与本轮各采集 8,192 个时延样本，P99 从 280 µs 升至 912 µs。两轮宿主机负载未固定，需在相同硬件、调度和流量条件下复测。该值与离线回放吞吐描述不同路径。
- **慢盘注入**期间核对 2,049 帧，内核丢帧计数为 0。另一次 30 秒混合负载完成 602 个监督周期，无超期，峰值 RSS 为 20,612 KiB。该混合负载的 `forwarded_copies=0`，不能用于判断 CAN 转发丢帧率。
- **历史基线**的本地同机对照使用 `f100865` 与 `d3bd4b0`。混合回放提高 2.1%，纯转发回放仍低 8.5%，过滤回放提高 8.8%。这组数据不能与 CI 父提交对照混算，尚无实车最坏时延或量产能力结论。

## 云端测试范围

[云端集成测试](../../tests/integration/test_cloud.py) 使用临时 CA、独立设备证书、回环 HTTPS 服务和 Mosquitto。覆盖身份错配、权限拒绝、登录及心跳、HTTPS 证书名称不匹配、错序和过期 ACK、坐标开关、加密补传及 MQTT 应用回执。云通信第一轮的[工作流记录](https://github.com/9theresa9/StarHub/actions/runs/52695306027)包含三项检查。后续结果以目标提交的运行记录为准。

## 产品功能和持续质量检查

- [产品测试](../../tests/integration/test_product.py)包括多信号解析、无效配置和质量转换、低压恢复、行程结束重启补传、虚拟模组断网重拨及缺失模组时的控制可用性。真实运营商接入尚未验收。
- [记录仪验证](../../tests/integration/test_vcan.py)在独立命名空间内比对双通道原始数据，含标准帧、扩展帧、RTR、错误帧及 64 字节 CAN FD。回放测试还覆盖 4 KiB 分段、保留数量、拒绝符号链接和跨进程归档完整性。
- quality 比对 cantools 转换输出，运行 Cppcheck 默认错误检查、带原子计数的 gcovr 覆盖率和独立无覆盖率插桩的 Helgrind 队列并发测试。覆盖率统计限定 Project 源码，执行[工作流](../../.github/workflows/linux.yml)选定的 17 项 CTest 和模拟 BlueZ 用例。并发检测范围仅为固定队列测试。host 与 sanitizers 另运行 cloud。sanitizers 开启 ASan、泄漏检测和 UBSan。
- quality 产物包含覆盖率 HTML/XML、Cppcheck 输出、Helgrind 日志、直接构建依赖的版本与许可证文本、Python 工具清单及转换矩阵。许可证检查验证声明存在，仍需人工审核再分发条件。性能中位数低于父提交的 80% 时给出警告，内容不一致则测试失败。

## 证书生命周期验收

在 GitHub 的 cloud 套件中，HTTPS 测试记录对端实际收到的证书序列号，检查半套文件、SIGHUP、自动检查、平台拒绝候选登录及旧身份恢复。短期证书自然到期后应暂停上报，成功替换后补发积压数据。MQTTS 使用独立 Broker 验证换证后的再次登录及身份代次。验收仅涉及临时 CA 和合成数据。

## 车载以太网与吞吐量

[以太网集成测试](../../tests/integration/test_ethernet.py)用 Python 标准库独立编码校验 SOME/IP 双向认证和 P05。覆盖无效配置、篡改、重复、跨号、回绕、进程重启、热换钥和空闲断开。DoIP 覆盖分片、粘包、路由拒绝、会话隔离、诊断写入拒绝和超长帧断开。

Linux NCU 每次运行的 host 任务在相同运行器编译第一父提交，执行[对比脚本](../../tests/integration/benchmark.py)。要求两个版本都支持相同的台架协议。五轮交替执行取中位数，校验两版输出一致。CAN 回放每轮 30 万帧，白名单转发、错误通道和未匹配各占三分之一。SOME/IP 每轮预热一次，再分别验证 2048 次串行快照和每批 32 条的流水线快照。结果包含主机调度、进程通信和客户端校验成本，不能推算物理总线带宽或整车最坏时延。

### 历史回退与优化路径

[首轮 Linux NCU](https://github.com/9theresa9/StarHub/actions/runs/53004336866/job/164118148213) 的混合回放从 `fd2fb89` 的 493 万帧/秒降至 `81e5535` 的 376 万帧/秒，触发低于父提交 80% 的告警。下表是修改前在同一台本地机器上分负载复现的结果。两份输入程序均来自 GitHub Actions。`f100865` 到 `fd2fb89` 只改了文档。每组五轮交替取中位数，包含文本解析和管道读写。

| 负载 | f100865 帧/秒 | 81e5535 帧/秒 | 预期 TX 行数 |
|---|---:|---:|---:|
| replay 混合 | 1,464,100 | 1,115,443 | 100,000 |
| replay_tx 仅转发 | 961,944 | 648,924 | 300,000 |
| replay_filter 入口拒绝和未匹配 | 1,416,695 | 1,052,085 | 0 |

下列命令仅用于复现历史回退，假定保留了 `dist/tbox` 的 `f100865` 基线及 `81e5535` 归档。复测新版时用 `"$STARHUB_BIN/tbox"` 作为第二个程序。

```sh
python3 -B tests/integration/benchmark.py dist/tbox dist/verify-81e55350/ncu-linux-x86_64-*/tbox --replay-only
```

此次修改保留原有混合输入和告警阈值。回放入口按 `command → Runtime::can → Runtime::dispatch(scope)` 逐帧处理。首条有效输入执行完整调度。随后同一虚拟时刻的纯路由帧可省略产品任务，车辆样本或信号撤销仍会触发应用调度。每条命令仍先检查持久化，再交付输出，下一条可回收已消费批次的容量。IPC 异步回复继续独占各自的消息。无周期路由和网络管理时，PduR 跳过期限状态比较，最小间隔仍由接收路径检查。

本次 [bench 调度计数](../../tests/unit/test_bench.cpp)和[回放输出顺序](../../tests/integration/test_replay.py)均已通过。三组吞吐及不同基线的比较见[当前验证结果](#当前验证结果)。

### 更早的以太网与回放测量

[GitHub 对比记录](https://github.com/9theresa9/StarHub/actions/runs/52703143993/job/163107151123)比较引入以太网的 `0e5b601` 和优化后的 `70d5dd3`。两版回放输出逐字节相同，认证快照解码结果相同。

| 负载 | 优化前 | 优化后 | 中位吞吐量比 |
|---|---:|---:|---:|
| 混合 CAN 文本回放（帧/秒） | 653,399.1 | 2,162,568.8 | 3.31 倍 |
| 回环 SOME/IP 认证快照（次/秒） | 20.0 | 18,913.0 | 945.64 倍 |

回放改为有界按行读取、字符串视图切分，减少逐字符流操作。以太网基线为每 50 毫秒最多处理一帧，优化后按 epoll 就绪事件处理，倍率主要反映等待时间的变化。尚未评估持续多端口负载下的 CPU 占用、P99 时延或物理 CAN 丢帧率。

[第二轮对比](https://github.com/9theresa9/StarHub/actions/runs/52704993410/job/163113191506)比较 `9de29ff` 与 `c112562`。每批 32 条的认证快照从每秒 780.4 次提高到 56,477.4 次，串行从 13,897.7 提高到 14,152.4。改动同时包含固定缓冲区、合并收发和 TCP_NODELAY，无法只归因到其中一项。该轮回放为 0.97 倍，后续继续优化回放批量读写。不同运行器的绝对速率不能直接比较。

## 混合负载与故障注入

[混合负载](../../tests/integration/soak.py)在常规 host 任务运行 30 秒，手动触发 Linux NCU 可指定 5 至 600 秒，默认 300 秒。先模拟诊断端停止读取和断线，再并行校验 IPC 合成 CAN、DoIP 报文及周期性重连的 SOME/IP 认证快照，输出 HEALTH、SCHED、ETH 与资源统计。长时间老化、实际 CAN 总线过载和物理链路抖动需要额外的硬件测试。

vcan 任务还会通过[独立网络命名空间](../../tools/test-ethernet.sh)验证 VID 错配被拒、组播 FindService、单播 OfferService、跨 VLAN 子接口的认证快照以及 gPTP 同步报文观测。两个端点处于同一个 VLAN 42，测试不涉及跨 VLAN 路由。

[首次 30 秒混合负载](https://github.com/9theresa9/StarHub/actions/runs/52705365023/job/163114410520)完成 109,454 次 CAN 控制端注入、230,992 次 DoIP 诊断和 488,448 次认证快照。600 个节拍无合并、无看门狗超时，最大间隔 51 ms。该结果仅对应这次运行。

## 回归覆盖

[黑盒回放](../../tests/integration/test_replay.py) 检查路由结果、过期、队列满载、断线和重试、GPS、围栏、里程、逻辑休眠、SOS、模拟 OTA、持久化与错误输入。

[Linux 集成测试](../../tests/integration/test_native.py) 启动真实子进程，验证空输入启动、后端配置错误、密钥长度、显式空验签参数禁止模拟成功、单调时钟触发 3 秒重试、重启后解密补发、文件独占、密钥权限、错密钥和篡改拒绝、NMEA、充电超时、供电中断升级、缺失验签参数和修改包拒绝。验签使用本地临时生成的测试密钥。没有接触真实密钥、云端、车辆或紧急号码。

[新增路由和诊断验证](../architecture/industry-alignment.md) 覆盖独立关组、休眠与唤醒、策略阻止期间保持发送故障、按状态筛选、抑制正响应、重复故障与恢复、冻结帧、加密重启和旧队列升级。连续触发并恢复 260 次发送故障后，扩展记录为 FF。读取重复 DTC 或计数为 256 的存档时，进程拒绝启动并保留原文件。

[监控和恢复测试](../interfaces/supervision.md) 通过 SIGSTOP/SIGCONT 验证周期超限、恢复和本机看门狗通知。已验证日志轮转、符号链接拒绝、队列快照恢复、待提交数据截断、进度倒退和非法诊断块。虚拟总线故障使用合成错误帧，不能代表物理控制器恢复。GitHub Actions 的各次结果以[工作流](../../.github/workflows/linux.yml)执行记录为准。

## 台架复现

```sh
"$STARHUB_BIN/tbox" < tests/fixtures/tbox.in
```

常驻服务另开终端运行 `python3 tools/bench.py < tests/fixtures/tbox.in`。两种模式都观察到 3 帧转发，6 条记录全部获得 ACK，剩余队列为 0，速度 513、SOC 80、充电状态 2、定位有效。该场景中的 ACK 由台架提供。

运行 `"$STARHUB_BIN/tbox" < tests/fixtures/diagnostics.in` 可复现[分组转发与诊断查询](../interfaces/diagnostics.md)。确认 rx=4、tx=2、tx_fail=1、blocked=1、collected=2，故障恢复后 faults=0、history=8，最后一行为 SELFTEST PASS。

## 评审边界

本轮未证明硬实时调度、掉电最后一笔事务、硬件安全、车厂生产云认证与实际车控能力。真实车型及法规符合性需要主机厂输入、需求到测试追溯、工具链检查、目标硬件资源预算、故障注入、HIL 和整车验收。具体缺口见[功能覆盖](../architecture/tbox-scope.md)。

## 统一下行业务验收

Linux NCU 增加 [commands 测试](../../tests/integration/test_commands.py)，覆盖只读权限、错误请求标识、控制字符、跳号、持久化及首次周期上报、移动车辆互锁、缺失车速、模拟寻车退出和签名镜像验证。另在 MQTTS 检查 GET VEHICLE，在隔离 BlueZ 下修改参数并切换到 HTTPS 检查命令进度。验收以目标提交的工作流结果为准。独立运行测试端无法替代 C++ 端到端验证。

## 统一通信验收

[同一套交付检查](../../tests/integration/session_contract.py)对 HTTPS 和 BLE 重放相同的错误序号、旧回执和成功确认。三种传输统一通过 COMM 查询。BLE 测试使用隔离 D-Bus 和最小 MTU 的模拟对端，验证未授权、密文被修改、无蜂窝网络、心跳及重试。失去信任后，将原队列交由同设备的回环 HTTPS 进程恢复，核对未确认序号和负载。现场仍需验证真实 BLE 传输、手机后台限制及平台去重策略。

## 记录仪与 BLE 验收

- [产品回放](../../tests/integration/test_product.py)核对事件首尾边界、重复触发、预录挤出、提前关机、配置拒绝及 BLE 休眠、迟滞和过期。双通道 vcan 测试还将事件 gzip 与原始 260 帧比对。
- [日志工具测试](../../tests/integration/test_recording_tools.py)读回 ASC、BLF 和 MDF4，验证 CAN FD、RTR、错误帧及相对时差。在本机回环验证 SFTP 主机信任、短读和符号链接拒绝。
- [BLE 隔离测试](../../tests/integration/test_bluez.py)在临时 D-Bus 验证指定控制器、授权失败、连接、异常读数和恢复。上车前仍需测试真实设备、休眠功耗、存储介质满载与断电恢复。
