# StarHub 四阶段改造与验证边界

示例沿用[快速开始](../../README.md#快速开始)中校验过的 `STARHUB_BIN` 目录。

[基线审查](../architecture/gateway-review.md) · [前后架构图、分层和启动链](../architecture/gateway-template.md) · [替换端口](../architecture/ports.md) · [Linux 实验手册](gateway-lab.md)

这里记录从 `f100865` 到验证分支 `d3bd4b0` 的改造。手写 C++20，借用 AUTOSAR Classic 的分层和端口思路。Linux 提供调度、网络、设备与线程。当前无标准 MCAL、AUTOSAR OS、完整配置生成器或整车认证结论。

| 阶段 | 原始问题 | 本次交付与独立验证入口 |
|---|---|---|
| 一、核心边界 | 合成路由和 DBC 互斥，Runtime 直接协调多项业务 | [GatewayPath](../../Project/RTE/gateway.cpp) 共享路由与采集，保留独立统计。[SessionPort](../../Project/RTE/session_port.hpp) 限制通信层访问范围。[UpdateFlow](../../Project/RTE/update.cpp) 管理一个在途验签。分别看 test_gateway、test_policy、test_session、test_update 和 test_transport |
| 二、Linux 平台 | 同步落盘影响事件线程，设备删除后原 fd 无法恢复 | [CheckpointWriter](../../Project/Platform/Linux/storage/writer.cpp) 异步提交，[FramePorts](../../Project/Platform/Linux/can/frame_port.cpp) 按端口隔离和重建，[Monitor](../../Project/Platform/Linux/ipc/monitor.cpp) 发布只读计数。对照 test_writer、test_ports、test_pressure 和 test_native |
| 三、车载网络 | 地址与时序固定，网关配置难复核 | [以太网实验](../interfaces/ethernet.md) 覆盖可配 SD 租期和通知间隔、P05 与认证 Data ID。[端口恢复与多 ECU](port-recovery.md) 说明 TARGET 和 ISO-TP。[配置实验](../interfaces/gateway-extensions.md) 覆盖 CAN FD/BRS、DBC 和 ARXML 帧目录往返。看 test_protocols、test_relay、test_ethernet、test_vcan |
| 四、工程验证 | 旧包数据与候选性能容易混淆 | [测量脚本](../../tests/integration/latency.py) 区分 TX、OK 和带 ACK 的吞吐。双总线、慢盘、混合负载分别记录帧序列、丢失、分位数和进程资源。GitHub 工作流保存原始日志 |

## 一条报文如何走完

1. `main.cpp → system::run`。最小入口 [core.cpp](../../Project/System/core.cpp) 只装配网关和指定后端。产品入口 [ecum.cpp](../../Project/System/ecum.cpp) 读取配置、恢复 NvM、构造 Runtime、恢复或读取路由，再按来源装载信号，完成恢复，再进入回放或常驻服务。
2. 常驻服务阻塞进程控制信号，创建 signalfd、timerfd 和 epoll，再启动配置所需的后台线程。主线程最后应用可选的 CPU 亲和性与 SCHED_RR，监督周期 10 至 50 ms，周期报文与网络管理另用绝对定时器唤醒。未主动修改主机调度策略。
3. `epoll_wait → CanEndpoint::handle → FramePorts::receive → Runtime::can → GatewayPath::receive`。来源取自端口绑定。先过滤诊断专用 ID，PduR 根据显式规则、组开关、总线状态和时序选出口，CanIf 与驱动核验发送能力。未许可时不转发。
4. 原始载荷独立交给 Com 或 Database。路由结果、采集结果和发送副本数分开计算。单帧仅有一个路由结果，核对 `rx = tx + tx_fail + blocked + rejected + unmatched + observed + bad_length`。多出口成功数按通道统计。控制器错误帧走 CanSM。
5. 车辆 runnable 可经 Outputs 发布事件。事件线程独占可变 NvM，写线程接管快照。持久代号推进后，控制端回复和通信任务才可放行。BLE、HTTPS 与 MQTTS 共用 SessionPort、请求编码和队头确认。失败会释放通道，旧连接回执失效。OTA 完成时重新核对授权、取消状态与车辆条件。
6. SIGTERM 或 SIGINT 到达 signalfd 后停止接收、等待存储与记录仪排空、撤销回调，按所有权释放线程与描述符。存储超时触发健康降级，不能强制取消内核 fsync。用户态[停机期限](../interfaces/supervision.md#常驻停机期限)到期后退出 124，内核不可中断等待仍需外部监督。

## 台架观察

新版产物可用后，在两个终端分别运行以下命令。先确认下载包的 REVISION 与目标提交相符。

```sh
NCU_BACKEND=service NCU_SOCKET=starhub-lab NCU_MONITOR=1 "$STARHUB_BIN/tbox"
```

```sh
python3 -B tools/monitor.py starhub-lab --samples 50
```

同 UID 的单个本机控制连接通过 SCM_RIGHTS 接收只读 memfd，拿到映射后释放控制连接。版本一面向 Linux x86-64，12 个小端 64 位字共 96 字节。定时发布，奇数表示写入中，前后序号不一致时重读。仅有累计计数、时间和正常停止标记。崩溃可能留下旧页，读者须留意时间是否推进。CPU、RSS、线程数、打开文件数和磁盘余量另用 RESOURCES 查看。

`NCU_PHC=0` 可在 service 模式选取 /dev/ptp0。维护线程通过 PTP_SYS_OFFSET_EXTENDED 获取三组系统、硬件、系统时钟样本，返回窗口最小一组的原始差值和窗口宽度。无设备、权限不足及不支持 ioctl 时报告状态。未调钟，差值可能包含 UTC 与 TAI 的时间尺度差异。虚拟网络时钟实验与物理网卡同步精度须分别验收。

| 场景 | 观察和判据 |
|---|---|
| 拔除 vcan1 | [隔离脚本](../../tools/test-vcan.sh) 仅在临时命名空间删除重建设备。A 仍可发往 C。B 恢复后两个生产者各送 4096 帧，逐批核对内容、重复、缺失和 kernel_lost。另两帧用于前置探测 |
| 事件与查询 | [运行时测试](../../tests/unit/test_runtime.cpp)覆盖同毫秒合并、时钟倒退、快照和拒绝经查询写入。核对每个输入仍有一次处理 |
| 周期规则 | [推进测试](../../tests/unit/test_route_cost.cpp)在 0、32、256 条规则下各推进十万次，核对帧 ID 顺序、发送次数、到期撤销及扫描数。host 分进程记录 `route-cost.log`。平均值包含内存发送回调，RSS 包含整个进程，不能推算实车时延 |
| 停机中断 | [测试专用包装](../../tests/integration/fsync_fault.cpp)依次阻塞文件同步、pending 目录同步和最终目录同步。发 SIGTERM 后检查 124、未提前应答、主文件与 pending 位置、连续两次重启深度。此处模拟进程中断 |
| 记录仪 | 在临时 vcan 命名空间注入首次 poll 错误和两次套接字创建失败，等待退避重建，再验证网关转发和两个方向的落盘内容。另注入分段目录同步失败，要求采集仍在线且写入失败可见 |
| 精简产品 | host 关闭三种实体传输，核对 ELF 不直接依赖 curl 或 mosquitto，运行传输、运行时、原生接口、产品与回放测试 |
| 慢盘与慢读端 | [故障注入](../../tests/integration/test_pressure.py) 只链接测试程序。阻塞首次同步，保留一个在途快照与一个脏代号。确认无提前 OK、模块超时告警、DoIP 慢读期间 2049 帧内容正确，普通主机使用 UDP 回环，隔离命名空间使用 vcan、EIO 后原文件仍可恢复 |
| 调度与资源 | SCHED 检查节拍唤醒延迟和 skipped。METRICS 检查事件开销、用户态转发峰值、storage_ack_peak_us、队列峰值及丢失。每 5 秒观察混合负载的 RSS、线程、fd 和 CPU 累计值。虚拟总线分位数包含测试进程调度及排队 |
| 传输故障 | [内存驱动](../../tests/unit/test_transport.cpp) 首次登录失败，验证 999 ms 尚未重试、1000 ms 重新创建通道、最终只确认一次队头。另验队满、过期命令和重连期间的旧回执 |

## 已取得的证据

旧版 GitHub 产物 `f100865` 的历史测量见下表。上一阶段的独立测量见[网关回归](gateway-regression.md)。SHA256SUMS 与 REVISION 已核对，20 项旧版回放通过。[原始记录](f100865-ipc.jsonl)和[历次数据](gateway-lab.md)可复核。每组 500 个合成输入，P50、P95、P99 取最近秩，单位为微秒。TX 指本机控制套接字的台架输出，OK 截止到该命令完成，吞吐另含逐条 ACK。

| 版本和配置 | TX P50 / P95 / P99 / 最大 | OK P50 / P95 / P99 / 最大 | 事务每秒 | 峰值 RSS KiB |
|---|---|---|---:|---:|
| f100865 关闭持久化 | 33 / 1534 / 2982 / 8616 | 61 / 1907 / 4399 / 8710 | 1351.05 | 18176 |
| f100865 加密持久化 | 776 / 5299 / 8857 / 13778 | 7515 / 19119 / 29129 / 40359 | 57.29 | 18304 |

两组 rx、tx、acked 均为 500，dropped 和 skipped 均为零。宿主调度、缓存与介质状态会影响数值。不能从这里推算新版本性能或物理 CAN 延迟。

本地允许的离线复核从仓库根目录运行。源码清单使用 tree-sitter 0.25.2 和 tree-sitter-cpp 0.23.4，不进入网关运行依赖。

```sh
python3 -B tests/architecture/check_layers.py
python3 -B tests/architecture/check_conventions.py
python3 -B tests/unit/test_generator.py
python3 -B tests/unit/test_tools.py
python3 -B tools/source_metrics.py --ref f100865
python3 -B tools/source_metrics.py
python3 -B tools/source_metrics.py --tests
```

以下为阶段性快照，未按 `d3bd4b0` 重新统计。统计范围为 Project 与 main.cpp 的 cpp 和 hpp，包含注释与空行。基线 117 个文件、7360 行、337 个有函数体的定义，当时的工作区 174 个文件、14105 行、678 个定义。至少十行的逐字相同函数体均未检出额外副本。语法树按条件、循环、case、三元和 catch 节点计数，台架 command 从 55 降至 19，serve 从 54 降至 29。总行数增加，计数没有覆盖语义重复、预处理分支选择、类型检查或链接。解析时仅归一化两种语法树工具不支持的写法，详见脚本。

## 已验证范围与待测项

服务器本地可编译和测试，正式 CI 验收以目标提交的 Linux NCU 结果为准。本次 [Linux NCU 53018623080](review.md) 已覆盖最小网关、独立以太网、精简与完整产品、Sanitizer、Helgrind、覆盖率、隔离网络和混合负载。已核对 JUnit、测量日志、产物提交号和校验和。工作流比较的是父提交 `e009830` 与 `d3bd4b0`。

记录仪套接字由采集线程独立重建，真实硬件拔插和故障恢复时延仍待验证。SD 仍只有一个回环订阅槽，DoIP 桥仅允许指定的只读请求，ARXML 仅限教学帧目录。实车 DBC、物理控制器、PHC、掉电恢复、整车压力与最坏时延均待台架验证。
