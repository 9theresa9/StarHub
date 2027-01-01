# 从回放到 Linux 事件驱动网关

## 环境和验收状态

在 Ubuntu 服务器本地可配置 CMake、编译、运行测试和执行基于编译器的检查。正式 CI 验收以目标提交的 [Linux NCU](../../.github/workflows/linux.yml) 结果为准。复核历史产物时，按[快速开始](../../README.md#快速开始)在仓库外解包并设置 `STARHUB_BIN`。下表区分旧基线与[当前合成验证](review.md)，不同套件的用例数不能直接相加。

|检查|基线 f100865|验证分支 d3bd4b0|
|---|---|---|
|程序来源|Linux NCU 52765650807，完整提交 f100865316211045df679bf5704dbe1587575dcd，已核验|[Linux NCU 53018623080](https://github.com/9theresa9/StarHub/actions/runs/53018623080) 四项任务通过，已核对 REVISION 和 SHA256SUMS|
|回归范围|replay 20、native 29、product 12、ethernet 7、commands 7、cloud 11，共 86 项通过|完整产品与 ASan/UBSan 各 29/29 项 CTest。另用已下载产物复核 21 项产品回放和 10 项路由用例，见[接口迁移](../interfaces/migration.md)|
|运行资源|执行过 8 秒 IPC、DoIP、SOME/IP 混合负载。旧程序的转发仅为台架 TX|30 秒混合负载，602 个监督周期，峰值 RSS 20,612 KiB。CAN 转发性能另看 vcan 任务|
|非编译检查|已核对源码、工作流和原有测试|分层、源码清单、注释与分支样式检查通过，命令见下文|
|扩展配置|原 passenger.signals 为旧版信号格式|12 项生成器和 4 项监控工具用例通过，cantools 40.2.1 生成的经典和 FD 矩阵分别与仓库样例一致。quality 产物包含依赖声明与工具版本|
|硬件及系统|本机无隔离 vcan 和 VLAN 台架。Mosquitto 缺失，使用临时目录内的 Ubuntu 预编译包重跑 cloud|已覆盖慢盘注入、隔离 vCAN、VLAN、gPTP 观测和队列 Helgrind。实车、物理断电和最坏时延仍待验证|

## 故障注入与转发延迟

[故障套件](../../tests/integration/fault_bench.py)仅在显式运行时产生合成流量，产品没有新增开关。每次先用 stdin 回放核对完整 TX 序列，再用同一份输入经 UDP 回环或隔离 vCAN 计时。两条路径都走现有白名单。使用当前分支的完整 `tbox`，在仓库根目录执行。

```sh
python3 -B tests/unit/test_fault_bench.py
python3 -B tests/integration/fault_bench.py build/tbox --seed 729 --frames 2048 \
  --drop-percent 10 --reorder-percent 25 --burst 32 --offline-frames 65 > fault-udp.json
# 需要已加载 vcan 模块及免交互 sudo。脚本在一次性网络命名空间内降权运行。
tools/test-vcan.sh build/tbox --fault-bench --seed 729 --burst 32 > fault-vcan.json
```

- 主负载为 1 至 65535 帧 `125`，载荷是唯一的小端序号。按种子在入口前随机去掉 0 至 99% 的帧，再从剩余序列的不重叠相邻对中随机交换 0 至 100%，数量向下取整。虚拟总线每批连续发 1 至 64 帧后收齐。将两个百分比和 `--offline-frames` 设为 0、`--burst` 设为 1 可测无故障串行对照。
- `--offline-frames` 为 1 至 128 时，虚拟蜂窝从已登录降至弱信号后断连。断连期间转发主负载，另发指定数量的 `123` 采集帧。上报队列容量为 64，满后丢弃新记录。恢复信号后等待重拨、重新登录、逐条 ACK，最后用 `125#FFFF` 验证仍能转发。仅模拟蜂窝承载和会话，不模拟射频或物理断线。
- JSON 的 `synthetic=true` 标记合成台架。`config` 保存种子及参数，`injected` 记录主动丢帧、交换对数、批数和断连次数。`replay`、`live` 的收发计数含采集帧和末尾探针。断网期间没有出队，故重连前的 `STATUS depth` 即 `outbox_peak`。`outbox_dropped` 表示丢弃的上报记录，`final_depth`、`acked` 和 `recovered` 核对恢复，未启用断网时恢复结果为 `null`。
- `live.forwarding_us` 仅统计主负载，从发送前到对应出口接收返回，用单调时钟计算最近秩 P50/P95/P99 和最大值，包含批内排队、内核和测试进程调度。`live.metrics` 中 `forward_peak_us` 是网关内部转发峰值，`frame_batch_peak` 是单次处理帧数，`reply_peak`、`storage_peak`、`log_peak` 是各自队列水位。`kernel_lost` 为 SocketCAN 内核接收溢出数，UDP 未采集该值，记为 `null`。数据不能用于实车或硬实时验收。

[Linux NCU](../../.github/workflows/linux.yml) 在 host 和 vcan 各运行一次默认场景，限时 2 分钟。错序、重复、意外丢帧、收发超时、队列计数或恢复不符均失败。P99 超过 50 ms 仅告警。报告分别保存在 `measurements-host/fault-udp.json` 和 `measurements-vcan/fault-vcan.json`。

## 旧版可重复测量

仅复现历史数据时，在仓库根目录对已核验的 `f100865` 执行 `python3 -B tests/integration/latency.py "$PWD/dist/tbox"`。每组 500 次，单个同 UID 的 SOCK_SEQPACKET 控制连接，每帧发送后读取 TX、UPLOAD、OK，再单独发送 ACK。时间从 sendall 前开始，单位 µs。P99 取排序后第 495 项。未包含 ACK 的往返。每组 rx、tx、acked 都是 500，dropped 和 skipped 为零。

|运行|持久化|TX 中位 / P99 / 最大|OK 中位 / P99 / 最大|进程 CPU µs|峰值 RSS KiB|SCHED 峰值 µs|
|---|---|---|---|---:|---:|---:|
|1|关闭|37 / 97 / 126|45 / 111 / 137|25384|18432|0|
|1|加密文件|54 / 898 / 1247|1958 / 5765 / 7574|341225|18432|5885|
|2|关闭|24 / 648 / 4404|37 / 1994 / 4497|68980|18432|2782|
|2|加密文件|565 / 5136 / 7074|6057.5 / 14184 / 22065|944583|18432|18025|
|3|关闭|33 / 2982 / 8616|61 / 4399 / 8710|77857|18176|1059|
|3|加密文件|776 / 8857 / 13778|7515 / 29129 / 40359|975261|18304|30964|

[第三轮原始数据](f100865-ipc.jsonl)使用最近秩法，500 项的 P50 取第 250 项，前两轮中位数按中间两项均值计算。第三轮的 transactions_s 包括单独的 ACK 操作。

第一组运行不足一个 50 ms 周期，峰值零不能用来证明无抖动。IPC 包含客户端调度和进程切换，各轮宿主负载不同。正式工作流在同一 runner 上依次测量第一父提交和当前提交。若第一父提交并非 f100865，只能作为相邻版本对比。建议后续在固定介质上交替运行两个版本并记录负载。异步提交仍必须等待持久确认，关注点是等待过程中其他输入的可用性。历史 IPC 数据不能推导当前回放增益或保证实时性。

参见[端口恢复实验](port-recovery.md)。当前版本已完成[合成台架验证](review.md)，实体设备需另外验收。systemd 示例使用临时副本将 ExecStart 替换为已有产物路径，已通过 systemd-analyze verify。未启动服务。

## 分阶段实验

|阶段|阅读和操作|应核对的现象|
|---|---|---|
|1 核心|读 [GatewayPath](../../Project/RTE/gateway.cpp) 与 test_gateway.cpp，执行[三总线回放](../interfaces/routing.md)|对照输入与出口副本计数。删除 COLLECT 后仍能转发，删除 ROUTE 后只采样。添加同 ID 回程边应拒绝启动|
|2 车型|用现有 passenger.signals 观察 `SIGNAL Motion.Speed`，随后 `TICK 500`。读 test_signals.cpp 和 test_routes.py|有效、超时、矩阵长度与转发长度分别判定|
|3 调度|执行 `"$STARHUB_BIN/tbox" < tests/fixtures/supervision.in`，对照 test_scheduler 和 test_native|Bus-Off 后需要 RESTARTED 加稳定期，虚拟时间不产生系统 watchdog 心跳|
|4 产品|执行 `"$STARHUB_BIN/tbox" < tests/fixtures/tbox.in` 和 `"$STARHUB_BIN/tbox" < tests/fixtures/diagnostics.in`，读 test_session.cpp|追踪事件入队、上传、ACK、冻结帧和相互隔离的诊断会话|
|5 常驻|运行 `NCU_BACKEND=service "$STARHUB_BIN/tbox"`，另一个终端执行下方监控命令|检查回复顺序、队列峰值、服务 CPU 和 RSS。未启用 vcan 时转发采样数应为零|
|6 SocketCAN|读取 test_vcan.py 和 tools/test-vcan.sh，在 Linux NCU 的隔离命名空间执行|三张虚拟网卡重映射、双向不同 ID、扇出、无自收、ISO-TP、Bus-Off、旁路记录仪|
|7 以太网|读 test_protocols.cpp，使用 `python3 -B tests/integration/test_ethernet.py "$STARHUB_BIN/tbox"`，再看 tools/test-ethernet.sh|对照 TCP 半包、超长、鉴权失败、重连、VLAN/SD 和 linuxptp 观测边界|
|8 故障恢复|读 test_writer.cpp、test_pressure.py、test_native.py 和 soak.py，在正式 CI 执行|检查慢盘期间的 CAN 数据完整性、写失败无 OK、主文件保留、pending 恢复、通信拥塞与停机排空|

```sh
printf 'STATUS\nBUSES\nSCHED\nHEALTH\nMETRICS\nRESOURCES\n' | python3 tools/bench.py
python3 -B tests/architecture/check_layers.py
python3 -B tests/architecture/check_conventions.py
```

## Linux API 与资源所有权

|接口|用法、所有者和边界|
|---|---|
|socket、bind、setsockopt|FramePorts 为每个通道绑定一个非阻塞驱动描述符，内置 SocketCAN 和回环 UDP，最多八个通道。ISO-TP 端点独立计数。错误订阅单独设置。EthernetServer 的 VLAN 绑定校验设备、VID 及地址，配置失败不回退|
|recvmsg、SO_RXQ_OVFL|按通道取内核累计丢帧计数并处理 32 位回卷。计数附在后续收到的数据报，末尾丢失可能未被观测。记录仪的 kernel_lost 另计|
|epoll_create1、epoll_ctl、epoll_wait|Fd 在析构时关闭。按就绪源分发，待写响应只监听 EPOLLOUT。控制端等待维护或检查点时临时移除读兴趣，完成后恢复。一次最多一条本地命令|
|timerfd、CLOCK_MONOTONIC|读取 64 位到期次数，按最早到期点统计 late_us、peak_us 和 skipped。WdgM 观察完成间隔，超过 250 ms 记录超限，连续三轮健康恢复|
|sigprocmask、signalfd|创建线程之前屏蔽信号，避免异步信号处理器访问业务状态。signalfd 通过 epoll 同步消费|
|AF_UNIX、SOCK_SEQPACKET|单个同 UID 控制端，普通命令 127 字节，CAN 命令 159 字节。MSG_TRUNC 检测超长，非阻塞发送短写则断开。Replies 最多 64 条，断开清空|
|jthread、BoundedQueue|工作线程持有不可变任务或副本。通信请求和完成各 4 项、候选身份 1 项，日志 64 项，记录仪 8192 项，维护请求和结果各 2 项。队列使用互斥量，不能保证无锁或硬实时|
|eventfd、fsync、rename|检查点线程完成后唤醒事件循环，只有成功完成才提升持久代号。加密临时文件、pending、正式文件的发布顺序见[存储恢复](../interfaces/supervision.md#存储提交中断)|

`METRICS event_peak_us` 从分发单个就绪项到本轮结束。`forward_peak_us` 从用户态取得 RAW 数据帧到成功写入出口，多个出口各采样一次，样本量为 forwarded_copies。它不包括内核接收排队、总线仲裁、发送完成或对端处理。`SCHED` 独立反映事件循环唤醒延迟。压力脚本从发送端到接收端另测虚拟总线突发 P99 和最大值。必须同时查看 tx_fail、出口 errors、kernel_lost、NvM dropped、日志和记录丢失。METRICS 的 log_peak、COMM 的 request_peak、result_peak、result_lost 及 RECORDER 的 queue_peak 分别定位日志、通信和记录队列压力。

## 正式验收与剩余风险

- host 在安装产品库之前以 `NCU_BUILD_TBOX=OFF` 构建独立目录并跑核心测试，再走完整产品。默认产品同时构建以太网库。另在 ethernet-only 目录核对独立以太网库与协议单测。不要把成功解析 YAML 当作工作流执行成功。
- test_slow_io 只在测试链接时包装 fsync。第一轮以 EIO 验证失败退出和旧存档，第二轮等待文件闸门并阻塞读取 DoIP 回复，检查无提前 OK。vcan 任务同时分 64 批注入 2048 帧和一帧采集输入，核对顺序、数量、持久队列峰值和溢出。普通产物不带这个开关。
- 持久化最多一个在途快照和一个待合并的脏状态。新输入继续更新有界 NvM，快照以最新完整状态覆盖中间状态。64 条上报队列满时拒绝新记录并报告故障。磁盘阻塞超过两秒停止喂狗，完成后可恢复。不可中断的内核写入不能由线程安全取消，常驻产品由[停机看护线程](../interfaces/supervision.md#常驻停机期限)限时退出，仍需外部进程监督。
- 控制端的 TX 是即时发送结果，OK、业务上报和命令回执受持久代号约束。未确认的新状态可能因进程崩溃丢失。外部端点应按设备和序号去重。故障注入不能代替真实掉电、文件系统损坏和介质寿命测试。
- 事件线程仍负责编码 NvM、格式化文本、队列同步与以太网认证计算。维护通过周期取回结果，等待中的控制端可能受慢文件影响。未验证长时间过载、优先级反转、跨网关环路、真实 CAN 控制器、收发器、电气层、硬件时间戳或车规资格。
