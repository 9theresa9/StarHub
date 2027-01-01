# 中央网关扩展实验

本页使用手写 CP 风格接口和合成数据，仅用于隔离台架。第一个实验从当前源码构建。后续实验使用历史提交 `d3bd4b0` 的 Linux NCU 产物，按[快速开始](../../README.md#快速开始)解包并设置 `STARHUB_BIN`。

## 自定义帧端口与白名单

在 Linux 上准备 CMake 3.20 以上版本、C++20 编译器和 Python 3。在仓库根目录执行以下命令，无需 T-Box 依赖、网卡或管理员权限。

```sh
cmake -S . -B build/pair -DNCU_BUILD_TBOX=OFF -DBUILD_TESTING=ON
cmake --build build/pair --target pair_gateway --parallel 2
ctest --test-dir build/pair -R '^pair_gateway$' -V
```

也可以直接用 `python3 -B tests/integration/test_pair_gateway.py build/pair/pair_gateway` 启动同一实验。[启动器](../../tests/integration/test_pair_gateway.py)创建两对私有 Unix 数据报套接字，将两个非阻塞端点通过 `pass_fds` 交给子进程。它只在临时目录中把[配置模板](../../examples/pair_gateway/whitelist.routes.in)的占位符替换为本次描述符编号。编号随进程变化，不能把模板直接交给普通网关。

```text
PORT A pair {source} RX
PORT B pair {sink}
COLLECT A
ROUTE A @Motion DRIVE B TO=331
```

1. **装配**。[示例入口](../../examples/pair_gateway/main.cpp)读取[车型 DBC](../../tests/fixtures/whitelist.dbc)，把名称目录交给 RouteTable，采集矩阵交给 GatewayPath。`@Motion` 解析为标准帧 ID 0x321、长度 4。只有示例注册 `pair` 工厂。示例拒绝其他驱动。
2. **传输**。PairPort 接管端点并设置 close-on-exec，FramePorts 校验非阻塞标志与能力。每次 receive 消费一包，复用 parse_frame 解析经典帧，来源由装配表决定。send 只向本机提交一份 TX 文本，拥塞返回 busy，不自行重发。端口析构关闭描述符。
3. **路由**。[serve_gateway](../../Project/Platform/Linux/can/standalone.cpp) 用 epoll 分发输入，沿 GatewayPath → PduR → CanIf → FramePorts 发送。更换介质时替换驱动工厂，更换授权或改写 ID 时只改路由表。采集权限来自 `COLLECT`，不会自动开放转发。

| 按顺序输入 | 预期结果 |
|---|---|
| 超过经典帧文本长度的包 | 驱动拒绝，`port_invalid_A=1`，不计入 rx |
| `323#FF` | 没有规则或信号，unmatched 加一 |
| `321#00` | 长度错误，bad_length 与 decode_errors 各加一 |
| `322#01` | Energy 仅采集，observed 加一 |
| `321#100EFFF6` | 采集并输出唯一的 `TX B 331#100EFFF6` |

启动器收到最后一帧后发出 SIGTERM，核对 `rx=4`、`tx=1`、`collected=2` 及各分类计数。第二轮只将 `TO=331` 改为 `TO=441`，预期输出 `TX B 441#100EFFF6`。另检查未知 DBC 名称、只读目标、驱动不支持 FD 时均拒绝启动。Linux NCU 的最小构建、host 和 sanitizers 通过 CTest 执行该用例。

## 从一帧开始

`gateway_core` 可回放策略和信号，也能通过 SocketCAN 与回环 UDP 收发。产品入口 `tbox` 额外提供控制套接字、诊断桥和后台配置重载。`gateway_sample` 单独打开外设。

```sh
NCU_ROUTES=tests/fixtures/gateway.routes NCU_SIGNALS=tests/fixtures/fd.signals \
  "$STARHUB_BIN/gateway_core" <<'INPUT'
CAN A 321#100EFFF6
CAN A 321#100EFFF6
CAN C 330#F00A
CAN D 332#12
TICK 100
TICK 150
NETWORK
STATUS
INPUT
```

第一帧应产生 `TX B 331#100EFFF6` 和 `TX C 331#100EFFF6`。第二帧间隔不足 20 ms，计入 limited。第三帧从位 4 开始复制 8 位，得到 `TX A 330#AF`。第四帧立即发送，100 ms 再发一次，250 ms 时过期。`NETWORK` 预期包含 `limited=1 expired=1 periodic=1`，还可看到 B 的管理心跳。回放只展示逻辑帧，实际线上封装见 [vcan 集成测试](../../tests/integration/test_vcan.py)。

```mermaid
flowchart LR
  I[SocketCAN 或回环 UDP] --> P[FramePorts 验证封装与时间戳]
  P --> G[GatewayPath]
  G --> R[PduR]
  G --> S[Database 或合成 Com]
  R --> M[Network 管理心跳]
  R --> Q[白名单与位映射]
  Q --> C[CanIf]
  C --> T[SocketCAN 或 Tunnel]
  E[timerfd 或 TICK] --> G
  L[本机 DoIP TCP] --> D[DiagnosticRelay]
  D --> K[内核 ISO-TP]
  K --> V[虚拟 ECU]
```

| 入口 | 代码职责 | 独立验证 |
|---|---|---|
| [RouteTable](../../Project/BSW/Communication/routes.cpp) | 限制资源，验证管理地址及改写后的有向图 | test_policy、test_generator |
| [GatewayPath](../../Project/RTE/gateway.cpp) | 汇合控制器状态和通信许可，独立结算转发与采集 | test_gateway、test_core |
| [PduR](../../Project/BSW/Communication/pdur.cpp) | 只处理已授权源帧，一条规则一个计时槽 | test_policy 的 timers |
| [Network](../../Project/BSW/Communication/network.cpp) | 单通道本地请求、释放、远端心跳 | management、remote_management |
| [Tunnel](../../Project/BSW/Communication/tunnel.cpp) | 跨介质载荷编解码 | packets、test_vcan |
| [Relay](../../Project/Platform/Linux/can/relay.cpp) | 连接、超时、短读写与内核传输 | test_relay、test_vcan |
| [Maintenance](../../Project/Platform/Linux/os/maintenance.cpp) | 后台构造策略，事件线程决定是否切换 | test_routes 的 test_reload |
| [DeviceInput](../../Project/Platform/Linux/device/input.cpp) | 独立进程一次性采样 | test_device 只验证参数 |

## 车型配置生成

```sh
python3 -B tools/gateway_config.py tests/fixtures/gateway.json /tmp/bench.routes \
  --catalog tests/fixtures/motion.arxml --header /tmp/bench.hpp
diff -u tests/fixtures/gateway.routes /tmp/bench.routes
python3 -B tests/unit/test_generator.py
```

[JSON 样例](../../tests/fixtures/gateway.json)内数值使用十进制。`frame` 从目录查出 ID 与字节数，也可以直接提供 `id` 和 `length`。把目录换为 `tests/fixtures/passenger.dbc` 应得到相同策略。生成头提供 `cp::config::routes` 字符串，可直接构造 RouteTable。各输出按单文件替换，运行时只读取 routes 文件。目录本身不增加许可。外部文件需要事先审核。

DBC 目录只读取 BO_。ARXML 只读取 CAN-FRAME 的短名、长度和 CAN-FRAME-TRIGGERING 的标准 ID，核对完整包路径和 DEST 类型。拒绝悬空引用和重名。`--export-arxml /tmp/bench.arxml` 可从帧目录导出可回读的教学子集。未进行 XSD 校验、I-SIGNAL 映射或 RTE 代码生成。信号转换单独使用 `tools/import_dbc.py` 和 cantools 40.2.1。经典 CAN 和 FD 一律输出 NCU2，每行末尾 0 表示经典帧，1 表示 FD，BRS 不改变信号布局。参见 [64 字节样例](../../tests/fixtures/fd.dbc)和 [信号矩阵](../../tests/fixtures/fd.signals)。

## 帧、时序和网络管理

- `BUS A vcan0 FD` 接收经典和 FD 帧。`RX` 或 `RXFD` 允许物理接口输入，禁止该进程向此口发送，包括心跳和诊断。接口需由台架预先启用。应用层只收不等同于控制器硬件静默，真实总线应额外核查驱动和收发器模式。
- `CAN A 323##0...` 表示 FD，`##1` 表示 BRS，`#` 表示经典帧。只允许 11 位标准 ID。FD 长度为 0 至 8、12、16、20、24、32、48、64 字节。不自动补齐或截断。每个源通道和 ID 最多一条许可。`IN`、`OUT` 可取 CAN、FD、BRS，缺省输入为 CAN、输出跟随输入。
- `TO=331` 改写目标 ID。`BITS=4,8,0,1` 依次表示源起点、位宽、目标起点、输出字节数。位 0 为第一个字节最低位。先清零目标，再复制授权位段。不执行物理量缩放、计数器重建或校验和重算。
- `MIN=20` 从上次获准尝试计算间隔。`EVERY=100 TTL=250` 首次立即尝试，期间只保留最新值，按最后一次有效输入计算过期时间。周期必须小于 TTL，MIN 不超过周期，单项最大 3600000 ms。错过周期只处理一次。周期相位和实际尝试时间分别记录。设置 MIN 后，下一次投递须同时满足相位与最小间隔，失败尝试同样参与限频。到达 TTL 直接撤销。掉线出口需收到新样本才恢复周期转发，其他健康出口继续工作。功能组关闭、源掉线、休眠或换表会撤销对应缓存。
- 64 KiB 配置最多 8 个通道、256 条规则。只按实际规则数分配独立限频和周期槽位。在线入口以单调时钟的绝对期限设置独立的一次性 timerfd。业务节拍仍用于周期监督。错过的发送点直接跳过，保留原始相位。回放按 TICK 推进。唤醒和执行仍受系统负载影响。
- `NM B 500 1 100 300 100` 为通道 B 预留 500，节点号 1，周期、静默期限、预休眠时间单位均为毫秒。台架心跳为节点号和 7 个零。`NM B RELEASE` 停止主动心跳，依次进入 READY、PREPARE、SLEEP。首次进入后两种状态时关闭普通路由、撤销本口信号和周期副本。重新请求或收到心跳后等待新样本。来自其他节点的有效心跳可回到 READY，`NM B REQUEST` 回到 ACTIVE。整机逻辑休眠或控制器离线优先。UDP 也走相同教学载荷，未实现标准 CanNm、UdpNm、ComM 全部状态和互操作。
- `STATUS` 按输入计数。`BUSES` 按出口累计实际发送，包括即时转发、周期副本和管理心跳。任一出口发送失败置 E10004，该口成功后解除其故障，其他失败出口仍保留。`NETWORK` 单列受限、过期、周期成功与失败、管理通道状态和计数。`limit_slots`、`periodic_slots` 是两类槽位数，`missed` 是未执行的有效周期数，`late_peak_ms` 为实际执行时相对最早到期点的最大迟到毫秒数，`scans` 是周期表扫描次数。`BUSES` 的 `usable_A` 等字段表示整机、端口、控制器和 NM 共同允许通信，路由规则和功能组仍单独校验。

## 以太网和诊断

`UDP C 35001 35002 SOMEIP` 只绑定 127.0.0.1，以固定对端端口收发。RAW 载荷为大端 16 位 ID、格式字节 0/1/2、长度字节、有效数据。SOMEIP 在相同载荷前加 16 字节通知头，服务 5101、事件 8001、协议和接口版本 1、客户端 0、非零会话号、类型 02、结果 0。仅丢弃相邻相同会话号，不提供鉴权或抗重放。此实验不使用产品 [VLAN 和 SOME/IP-SD 服务](ethernet.md)。外部节点再次转发产生的回路需要系统级检查。

`DIAG A 1001 700 708 35003` 在产品启用实际总线后监听回环 TCP 35003。测试仪 0E00 先激活，再向逻辑地址 1001 发送 8001。仅接受单 DID 读取 22 和按状态掩码查询 19 02。内核以 700 发往虚拟 ECU，以 708 接收，成功提交后回 8002，校验响应后发 8001。可声明[最多八条 DIAG 与 TARGET 映射](../verification/port-recovery.md)，每个 DIAG 端口同时最多一个请求，响应上限 512 字节，请求上限 2 秒，空闲上限 10 秒，超时断开。同一连接拒绝并行请求。配置保留地址，禁止普通规则占用，不能与同一通道的 NM 共用。原有本地 Dcm 和 7E0/7E8 端点独立保留。未覆盖功能寻址、诊断写入、多测试仪和安全认证。

## 重载与失效

常驻产品以 `NCU_ROUTES` 指定候选文件。版本表首次启动或显式配置 `NCU_ROUTE_STATE` 时，在服务就绪前发布基线。无版本的旧表按版本 0 处理，未指定状态文件时首次重载才发布。状态文件默认是候选路径加 `.active`，同目录用 `.lock` 后缀锁定同一快照的发布者。只读配置目录应显式指定另一处可写的私有状态路径，并与其他业务文件分开。

1. 在候选文件所在文件系统原子替换候选，向同 UID 控制端发送 `CONFIG RELOAD`。维护线程校验版本严格递增、通道和采集源不变、网络和诊断接线兼容，再准备全部周期缓存。
2. 在状态目录写临时文件，同步文件、原子替换并同步目录。事件线程校验并切换，清空旧规则缓存，保留累计统计。通过 `NETWORK` 查询实际版本。改写失败且未替换时继续使用旧表。替换后目录同步失败会让服务报错退出，重启时须核对恢复版本。
3. 存在快照时优先恢复快照，即使候选已变。校验绑定原候选路径字符串和规则内容，损坏、权限不符或重复发布则拒绝启动。需要更换接线时，停服后使用独立的新状态路径并核对基线。回放和最小入口直接读配置。CRC 只检测意外损坏，无法防止人为删除或替换快照。未提供签名、防恶意回滚或多文件事务。

`METRICS route_reload` 记录最近一次已处理的重载结论。`IDLE` 尚未处理，`APPLIED` 已切换，`UNAVAILABLE` 缺少存储，`INVALID` 规则解析失败，`INCOMPATIBLE` 版本或接线不兼容，`IO` 文件或锁错误，`BUSY` 请求未入队，`EXHAUSTED` 准备候选时内存不足。控制回复仍为 `OK` 或 `REJECTED`，提交状态不确定会退出。

## 时间、监控和外设

`METRICS` 中 `observed_tai_ns` 是最近一次用户态接收观察时间。`load_permille_A` 为运行以来观察到的收发占线时间估算，`RATE A 500000 2000000` 只提供计算参数。经典和 FD 分别按 47、67 位估算开销，BRS 数据段采用数据速率。内核过滤、位填充、错误重发、其他进程及诊断会影响误差。`kernel_lost` 仅反映已收到溢出通知的 CAN 套接字，`tunnel_invalid` 单独记录隧道异常。

`RESOURCES` 提供线程数、当前与峰值 RSS、CPU 累计时间、磁盘余量和同一采样窗口的 MONOTONIC、REALTIME、TAI。`sample_span_ns` 为采样窗口宽度。记录仪保持原有 realtime_ns 和 virtual_ms 文件语义，不能直接把它们当作 TAI。调度只用单调时间。可分别选用 [PTP](../../config/linuxptp/ptp-bench.cfg) 和 [gPTP](../../config/linuxptp/gptp-bench.cfg) 观察配置，向已运行的 linuxptp 查询 `tools/gptp-status.sh /run/ptp4lro ptp` 或末参数 `gptp`。未测时钟锁定、PHC 和硬件时间戳精度。

独立程序读取 `NCU_INPUT`，例如 `gpio:0:5` 申请 gpiochip0 第 5 根输入，`spi:1:0` 读取 spidev1.0，`i2c:2:72` 从十进制地址 72 读取当前指针的一个字节。只在确认接线、设备权限和器件读协议后运行 `"$STARHUB_BIN/gateway_sample"`。SPI 会产生时钟，读操作也可能清空外设状态。程序没有寄存器初始化、自动扫描或真实板卡适配。驱动阻塞可能拖延独立采样进程退出。

## 验收顺序

1. 离线核对生成器、示例矩阵、依赖方向和注释。
2. 按[验证记录](../verification/review.md)核对目标提交的 Linux NCU 结果。先看最小构建、单元测试和回放，再看服务重载、vcan 双向收发、诊断分段与超时。
3. 检查持续负载、慢盘、通信阻塞和队列压力的原始测量，比较输入守恒、发送失败、内核丢帧和峰值延迟。旧版数据只作基线。
4. 在隔离硬件台架验证控制器静默、FD/BRS、时钟误差、外设、总线负载估算及故障恢复。尚无量产、功能安全、网络安全或硬实时验收结论。
