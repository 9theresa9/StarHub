# Linux 运行与台架接口

适用于完整产品。最小入口和多通道配置见 [CAN 路由](routing.md)。

## 运行方式

按[快速开始](../../README.md#快速开始)校验已下载的 GitHub Actions 产物并设置 `STARHUB_BIN`。执行 `"$STARHUB_BIN/tbox" < /dev/null` 可检查启动行与正常退出。运行前确保没有设置用于其他测试的 NCU 环境变量。

| 模式 | 启动命令 | 输入与时间 |
|---|---|---|
| 回放 | `"$STARHUB_BIN/tbox" < tests/fixtures/tbox.in` | 每行一条命令，虚拟时间从零开始，TICK 推进 |
| 常驻 | `NCU_BACKEND=service "$STARHUB_BIN/tbox"` | 默认使用本机 Unix 域控制套接字，timerfd 每 50 ms 唤醒，拒绝 TICK |
| 虚拟 CAN | `NCU_BACKEND=vcan "$STARHUB_BIN/tbox"` | 默认 vcan0 收，vcan1 发，无控制端 |
| 常驻并接虚拟 CAN | `NCU_VCAN=1 NCU_BACKEND=service "$STARHUB_BIN/tbox"` | 同时启用本地控制与虚拟 CAN，默认转发目标为 vcan1 |

常驻服务也可直接用 `NCU_BACKEND=service "$STARHUB_BIN/tbox"` 运行。启动后在另一个终端执行 `python3 tools/bench.py < tests/fixtures/tbox.in`，或运行 `python3 tools/bench.py` 逐行输入。默认使用 Linux 抽象套接字 ncu-tbox，环境变量 `NCU_SOCKET` 可替换名称，两端保持一致。

协议为 AF_UNIX SOCK_SEQPACKET，每个包一条文本命令，普通命令最长 127 字节，以 `CAN ` 开头的命令最长 159 字节，不带换行。单次只接受一个同 UID 客户端。每个请求以 OK 或 REJECTED 消息结束，期间可以收到 TX、LOGIN、HEARTBEAT、UPLOAD 等异步消息。示例客户端仅在提交请求时读取，观察心跳时应持续读取套接字。仅离线台架模式可以注入登录和 ACK，控制端断开时撤销模拟会话。启用[统一通信](communication.md)后由选定对端提供回执，控制端断开不影响业务会话。SIGINT 或 SIGTERM 触发退出并打印统计。

回放每轮最多读取 8192 字节，按行解析、逐条提交，下一次阻塞读取前刷新输出。普通命令最大 127 字节，CAN 命令最大 159 字节，忽略空行和 # 开头的注释。进程返回 0 表示正常结束，2 表示某行被拒绝，1 表示启动或运行错误。

所有 NCU 环境变量均在进程启动时读取一次。云服务可重新读取相同路径的 TLS 文件。修改路径或后端后重新启动进程。升级镜像、签名和公钥的文件内容仍在每次 OTA READY 时重新读取。

[运行监控与恢复](supervision.md) 说明 NCU_ISOTP、NCU_LOG_DIR、systemd 看门狗、虚拟总线隔离测试和中断恢复。

## 命令

| 指令示例 | 效果 |
|---|---|
| `CAN A 123#0102` | 三位十六进制 ID 和 0 至 8 字节，参见[信号表](vehicle-profile.md) |
| `ROUTE ENERGY OFF`、`ROUTE ENERGY ON` | 按 DRIVE、BODY 或 ENERGY 设置向 B 口转发的请求，默认全开。关组不影响本地采集 |
| `ROUTES` | 查看三组有效开关。逻辑休眠时全关并停止 CAN 采集，唤醒后恢复组请求，重启回到默认值 |
| `UDS 190201`、`UDS 190220` | 按状态掩码读取当前或历史故障，详见[诊断与冻结帧](diagnostics.md) |
| `BUSES`、`BUS B OFF`、`BUS B RESTARTED` | 查询各通道状态和出口计数，后两条仅回放允许注入 |
| `HEALTH`、`RESOURCES`、`TRACE` | 运行监测、进程资源、最近的故障变化 |
| `METRICS` | service 模式下查询事件与转发耗时、接收溢出、持久化和应答队列峰值 |
| `OBSERVE` | 一次读取网关、通道、待发队列和 DTC，见[结构化监控导出](#结构化监控导出) |
| `TX DOWN`、`TX UP` | 模拟所有出口发送不可用、恢复 |
| `IGN 1`、`IGN 0` | 点火、熄火，重复输入不重置行程 |
| `TICK 3000` | 从零开始推进虚拟毫秒时钟。负数、溢出和超出时间范围均拒绝 |
| `GNSS 100 200` | 合成纬度和经度，单位 10⁻⁷ 度，范围 ±90° 和 ±180° |
| `FENCE -100 -200 100 200` | 南、西、北、东边界，同定位单位。边界算内，首次定位只建基线，后续进出产生事件。不支持跨日界线 |
| `IMU 0 0 1000` | 三轴 mg，每轴 ±32000。合成幅值超出 0.8 至 1.2 g 区间产生运动变化，达到 4 g 产生冲击边沿。阈值只供回放 |
| `TRIP` | 输出行程号、时长 ms、车速积分米数、运动和围栏状态。未知围栏为 -1 |
| `CERT`、`CERT RELOAD` | 查询云端设备证书有效期与换证结果，或触发[凭据重载](cloud.md#在线换证) |
| `COMMANDS` | [下行业务](commands.md)权限、最近命令序号、上报周期、模拟寻车状态与拒绝次数 |
| `COMM` | 查询当前通信方式、回执及失败计数 |
| `LINK UP`、`LINK DOWN` | 模拟通信链路，逻辑休眠期间拒绝连接 |
| `LOGIN_OK`、`ACK 1` | 登录成功，或确认指定的在途序号。旧 ACK、越序和重复 ACK 拒绝 |
| MARK | [锁定事件窗口](recorder.md#事件片段)，需启用事件录制 |
| `PERIPHERAL` | [外设电量与连接状态](ble.md)，仅虚拟设备接受模拟输入 |
| `RECORDER` | [整车原始记录仪](recorder.md)状态、接收、写入、丢失和错误计数 |
| `SIGNAL 消息.信号`、`SIGNAL A:消息.信号` | 读取[矩阵](routing.md#多总线采集实验)当前值或替代值及质量，多表须带通道 |
| `POWER`、`CELL` | [电源及模组](power-cellular.md)状态。支持 ACC、WAKE、WAKE_TIMER 和虚拟网络控制 |
| `SCHED` | 当前事件线程 CPU、调度策略、优先级、最近及峰值唤醒延迟、合并节拍数。见[调度策略](supervision.md#调度策略) |
| `ETH`、`KEY RELOAD` | service 查询[以太网台架](ethernet.md)状态或更换 SOME/IP 独立密钥 |
| `STATUS`、`DTC`、`CLEAR` | 查看状态、故障位或清除已恢复的历史故障 |
| `SELFTEST` | 检查静态路由及 FIFO 与会话不变量 |
| `UDS 22F189` | 通过十六进制 PDU 读取台架版本。支持 3E00、22F189、22F1A0、22F1A1，后两项读取当前与历史故障 |
| `SOS`、`SOS_CLEAR` | 本地锁存与解除。普通记录可能因满载丢失，锁存和计数仍保留在内存，不对外拨号 |
| `OTA BEGIN`、`OTA READY`、`OTA OK`、`OTA FAIL` | 下载状态、签名检查、试运行确认或中止。无物理刷写 |
| `REMOTE UNLOCK` | 所有单参数远控请求均拒绝并计数，不发送车辆动作 |

| `BAT 12400` | 电源毫伏，允许 0 至 30000。低于 9000 或高于 16000 会阻止升级 |
| `NMEA $GNRMC,...*HH` | 带校验字节的有效 GPRMC 或 GNRMC，转换为以 10⁻⁷ 度为单位的坐标 |
| `CAN A 127#02` | 合成充电状态，0 至 3，5 秒后失效 |

## 状态与故障

STATUS 的 blocked 统计分组、休眠或通道状态阻止所有出口的帧，不计发送失败，也不影响已有的转发故障。mode 依次为 0 驻车、1 点火、2 逻辑休眠。session 为 0 离线、1 等待登录、2 在线。update 为 0 空闲、1 下载、2 试运行。无效的速度、SOC 或充电状态使用 -1。`UDS 22F189` 返回固定的台架版本字符串，不能用于确定实际固件版本。

| 位值 | 1 | 2 | 4 | 8 | 16 | 32 | 64 | 128 | 256 | 512 | 1024 | 2048 |
|---|---|---|---|---|---|---|---|---|---|---|---|---|
| 含义 | 信号非法 | 车速过期 | 定位过期 | 转发失败 | 队列满 | 确认超时 | SOC 过期 | 供电异常 | 充电状态过期 | A 口离线 | B 口离线 | 调度超限 |

C 至 H 离线依次占用 4096、8192、16384、32768、65536、131072。故障位图需用 32 位读取，详见[诊断映射](diagnostics.md)。

## 持久化和验签

默认队列和故障记录只保存在内存。设置 `NCU_OUTBOX` 后两者写入同一快照。实时模式要求同时设置 `NCU_KEY_FILE`，文件必须是当前用户拥有、组与其他用户没有权限的 32 字节原始密钥。使用可信的独占目录。测试示例仅在创建新队列时生成一次密钥。

```sh
bench=$(mktemp -d)
(umask 077 && openssl rand 32 > "$bench/key")
export NCU_KEY_FILE="$bench/key" NCU_OUTBOX="$bench/queue"
NCU_BACKEND=service "$STARHUB_BIN/tbox"
```

重启需保留同一密钥。NCU1 使用 libsodium secretbox 保护队列和诊断记录。错误密钥、数据损坏和并发占用会导致启动失败。仅回放模式允许无密钥的 NCU0 明文校验块，只能使用合成数据。临时文件同步后先发布 .pending，父目录同步后再原子替换主文件并同步目录。队列中只有定位和 SOS 事件可能包含坐标。

快照内部格式 DM1 在末序号与队列前加入诊断块字节数和记录。新版本支持读取旧版纯队列，下一次保存时自动升级。旧版程序无法读取升级后的快照，计划回退时请预先备份原文件及其对应密钥。诊断记录按 DTC 存储，重启恢复历史、次数和冻结帧，当前故障重新检测。非法长度、重复或未知 DTC 和越界字段会导致启动失败。

实时模式的 OTA READY 从 `NCU_IMAGE` 读取不超过 16 MiB 的本地测试包，`NCU_SIGNATURE` 与 `NCU_OTA_PUBKEY` 分别指向 64 字节原始 Ed25519 分离签名和 32 字节原始公钥。验签失败时终止事务。回放若三个变量均未指定，会模拟通过验签，便于独立测试状态机。任一变量存在即要求完整验签。没有实施安全启动、签名密钥轮换、版本防回退或实际安装。

## 结构化监控导出

使用包含 `OBSERVE` 的新版 `tbox` 和同版本的 [monitor.py](../../tools/monitor.py)。以下命令从当前仓库根目录执行，前两条读取已运行的 service，第三条独立回放合成输入。

```sh
python3 -B tools/monitor.py ncu-tbox --format json
python3 -B tools/monitor.py ncu-tbox --format prometheus
printf 'CAN A 123#0102\nCAN A 555#01\nOBSERVE\n' | build/tbox | python3 -B tools/monitor.py - --format json
```

每次输出一份 UTF-8 文档，不启动 HTTP 服务。指定格式时不需要 `NCU_MONITOR`，沿用同 UID、单控制连接限制。已有控制客户端可直接发 `OBSERVE` 或调用 `monitor.observe(peer)`，避免断开模拟会话。服务回复以 `OK` 结束。标准输入只接受一组快照，不能混入单独的 `STATUS`、`BUSES` 或第二组快照。缺行、重复字段及无效计数会让工具以非零状态退出。省略 `--format` 仍读取原版本一共享页，支持 `--samples`。

| JSON v1 字段 | 口径 |
|---|---|
| `ms`、`frames` | 单调毫秒及 STATUS 累计值。`rx` 为输入，`tx` 为按输入结算的成功转发。`dropped` 汇总 unmatched、rejected、bad_length、blocked，保留各分项。仅采集 observed 和尝试失败 tx_fail 单列 |
| `buses`、`frames.sent_copies` | 按通道列出状态、可用性、发送、错误和抑制计数。副本数为各出口 sent 之和，包含周期发送，扇出时可超过 tx |
| `outbox` | 重试与待发共用队列。`depth` 包含在途队头，`peak` 从启动恢复深度开始累计，`capacity` 为容量。`in_flight` 为 0 或 1，`retries` 仅计在途队头的重发次数。`dropped` 为上报记录丢弃数 |
| `dtc.codes` | 按六位十六进制码排序的 UDS 19 02 FF 结果，含原始状态字节 status、当前 active 和历史 history。无故障时为 `[]`，读取不刷新已有诊断会话 |
| `platform` | service 复用 METRICS 的 forwarded_copies、kernel_lost、reply_peak、storage_peak 和 log_peak。kernel_lost 仅统计端口报告的溢出，零值不能证明链路无损。回放为 `null`，对应指标省略 |

[Prometheus 文本格式](https://prometheus.io/docs/instrumenting/exposition_formats/)使用 `starhub_` 前缀，累计量以 `_total` 结尾，水位与状态为 gauge。例如 `starhub_frames_unmatched_total`、`starhub_bus_sent_total{bus="B"}`、`starhub_outbox_peak` 和 `starhub_dtc_status{code="E10001"}`。无故障时 `starhub_dtc_count` 为 0，不生成虚构的故障码序列。
