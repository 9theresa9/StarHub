# 整车 CAN 原始记录仪

示例沿用[快速开始](../../README.md#快速开始)中校验过的 `STARHUB_BIN` 目录。

## 开始记录

准备好 Linux 已启用的 SocketCAN 接口和有足够空间的专用存储。用 GitHub 编译产物启动独立记录服务。以下示例选择归档模式，保留每个分段。

```sh
install -d -m 700 "$HOME/ncu-can"
NCU_BACKEND=service NCU_RECORD_DIR="$HOME/ncu-can" NCU_RECORD_FILES=0 "$STARHUB_BIN/tbox"
```

另开终端执行 `printf 'RECORDER\n' | python3 tools/bench.py`。按 Ctrl+C 或发送 SIGTERM 正常停止，等待日志统计和进程退出后再移除介质。只读采集不需要设置 NCU_VCAN，不会主动发送 CAN 帧或修改接口速率。物理网段的接线、终端电阻、收发器静默模式和波特率由硬件集成负责。程序无法读取未接入设备的其他网段。

| 配置 | 默认 | 行为 |
|---|---|---|
| NCU_RECORD_DIR | 关闭 | 进程用户独占目录，权限 0700，拒绝末级符号链接，不要与故障日志共用目录 |
| NCU_RECORD_KIB | 65536 | 每段上限，范围 4 至 1048576 KiB，含 CSV 表头 |
| NCU_RECORD_FILES | 8 | 2 至 64 保留最近 N 段，0 保留全部归档段 |

循环模式以 `ncu-can-0.csv` 为最新段，序号越大越早。重启后首帧创建新段。默认容量为 512 MiB，轮转会替换最旧段。减小保留数量之前请归档先前的旧段，超出新编号范围的历史文件不自动清理。归档模式使用 `ncu-archive-<启动时间纳秒>-<段号>.csv`，按启动时间和数值段号排序。归档不自动删除数据，应使用单独分区并监测可用容量。建议按台架实测字节率规划存储时间。文件为 0600 明文，原始帧可能包含隐私数据，建议使用受控的加密介质。原始记录不会自动上传。

## 采集路径

[采集线程](../../Project/Platform/Linux/recorder/capture.cpp)使用独立 [SocketCAN RAW 套接字](https://docs.kernel.org/networking/can.html)，绑定接口索引 0，接收当前网络命名空间内可见的经典 CAN、CAN FD、扩展帧、远程帧与驱动报告的错误帧。无需 DBC，不受 PduR、诊断过滤、路由开关或应用逻辑休眠限制。系统深睡、驱动丢帧以及其他处理器内部的通信不可见。不支持 CAN XL。

运行中发生 poll 硬错误、挂断或不可恢复的 recvmsg 错误时，采集线程关闭自己的套接字，从 100 ms 开始退避，最长 5 s，停机可中断等待。每次重新绑定都恢复时间戳、CAN FD、错误帧与溢出计数配置，并重置新套接字的溢出基准。启动时无法绑定仍直接报错。

`RECORDER` 的 `capture_online=1` 只代表采集套接字已绑定。总线静默、单个设备消失不一定会使全总线监听报错。`gaps` 统计采集中断次数，缺口期间实际丢帧数未知。`reopens` 和 `open_errors` 分别累计重建成功和失败次数。`write_failed=1` 表示写入或同步已失败，须检查介质后重启。离线回放没有采集套接字。

[写入线程](../../Project/Platform/Linux/recorder/storage.cpp)独立消费 8192 条固定队列，按接收顺序写入，每秒、轮转及正常关闭时同步有变更的文件。拥塞时拒绝新帧并计数，避免阻塞网关。关机有界排空内核接收缓存，再排空应用队列。异常断电可能损失未同步的尾部记录。写入失败后停止写盘并持续计数，修复介质后重启。不能据此保证实车满载零丢帧。

`RECORDER` 返回进程启动以来累计值。captured 是进入应用的帧数，written 是成功写入的帧数，轮转后不回退。queue_lost 为应用队列丢失数，kernel_lost 为套接字接收溢出累计值，依靠[后续帧携带的内核统计](https://man7.org/linux/man-pages/man7/socket.7.html)。errors 包括接收、格式、落盘及同步异常，rotations 为本次启动内的轮转次数。活动采集中 captured 与 written 的差值可能包含尚未写入的帧。验收时核对最终统计、源端帧数和文件内容。

## CSV 字段

| 字段 | 解释 |
|---|---|
| time、clock | 实时帧为内核接收时间 realtime_ns，纪元纳秒，缺少时间戳为 0。台架命令为 virtual_ms，程序启动后的调度毫秒 |
| ifindex、channel | Linux 网络接口索引及名称。注入命令使用 0 和 A/B，名称无法解析时为问号 |
| direction | Linux 本机发送回环为 TX，其他接收为 RX。无法由此判断真实发送 ECU 身份 |
| id、extended | 八位十六进制 ID 和扩展位。错误帧的 ID 为错误类别掩码 |
| kind | CAN、FD、RTR 或 ERR |
| dlc、length、fd_flags | DLC、有效长度和 Linux CAN FD 标志。RTR 保留请求长度，数据列留空 |
| data | 按总线顺序保存十六进制数据，最多 64 字节 |

离线回放无需 CAN 网卡，使用 `NCU_RECORD_DIR="$HOME/ncu-can" NCU_RECORD_FILES=0 "$STARHUB_BIN/tbox" < tests/fixtures/tbox.in`。回放同步写入，接收帧在过滤前记录，模拟发送成功另记 TX。服务模式的台架注入与实车来源可按 ifindex 区分。整车采集期间应避免注入台架命令。

## 事件片段

在常规录制配置上增加 `NCU_EVENTS=1`。开启后，手动命令 `MARK`、车辆应用上报的碰撞上升沿及 SOS 触发[事件录制](../../Project/Platform/Linux/recorder/incident.cpp)。触发源来自当前应用事件和本机接口。未接入实车 IMU 或 SOS 信号时，需要先完成车型适配。合成测试示例使用虚拟时钟。

```sh
folder=$(mktemp -d)
printf 'CAN A 555#01\nTICK 100\nMARK\nCAN B 321#02\nTICK 20000\n' |
  NCU_RECORD_DIR="$folder" NCU_EVENTS=1 "$STARHUB_BIN/tbox"
gzip -dc "$folder"/ncu-event-*.csv.gz
```

| 环境变量 | 默认值 | 含义 |
|---|---|---|
| NCU_EVENT_PRE_MS | 10000 | 触发前窗口，0 至 60000 ms |
| NCU_EVENT_POST_MS | 20000 | 触发后窗口，0 至 60000 ms |
| NCU_EVENT_FRAMES | 32768 | 预录容量，1 至 131072 帧，默认约 10 MiB 内存 |

按所有通道的合计峰值帧率乘预录秒数估算容量。例如每秒 6000 帧、预录 10 秒，至少需要 60000 帧。回放按调度毫秒截取，常驻服务按进入队列时的单调时钟截取，窗口含端点。CSV 内的原始时戳不变。触发前缓存只覆盖本进程已收到的帧。触发后的帧直接写入 gzip 流。窗口内重复触发会合并原因并延长后录时间。常驻模式在收到后续帧或空闲检查时完成封包，回放在后续帧、下一次触发或退出时完成。

发布文件名形如 `ncu-event-<创建纪元纳秒>-<首次触发毫秒>-manual-impact-sos.csv.gz`，仅列出现过的原因。临时文件以 .part 结尾。事件文件独立于主记录轮转，**不会自动清理**，频繁触发可能耗尽同一分区，应规划归档、容量告警和清理。常驻服务 MARK 成功表示触发已入队，应核对最终文件和 RECORDER 计数。

- triggers 与 clips 分别统计处理的触发次数和成功发布的片段数。event_errors 统计触发排队、打开、压缩、同步和发布错误。
- pre_evicted 是预录窗口内因容量不足被挤出的累计帧数。预录缺口、提前退出或写线程观测到采集缺口时会标注 `-partial`。统计上报可能滞后，应同时核对源端和丢帧计数。断电可能留下不完整的 .part 文件。

## 压缩和导出

在分析机上对已关闭的文件运行[导出工具](../../tools/can_logs.py)。gzip 压缩仅需 Python 标准库。其他格式使用 [python-can](https://python-can.readthedocs.io/en/stable/file_io.html) 和 asammdf，建议在独立 Python 3.12 环境安装。使用上例目录执行以下命令。

```sh
python3 -m pip install -r tools/recording-requirements.txt
python3 tools/can_logs.py "$folder/ncu-can-0.csv" "$folder/ncu-can-0.csv.gz"
for ext in asc blf mf4; do
  python3 tools/can_logs.py "$folder"/ncu-event-*.csv.gz "$folder/sample.$ext"
done
```

输入为原始 CSV 或 gzip CSV。导出 ASC、BLF 和 MDF4 时打印通道映射。台架 A、B 分别为 1、2，实车按接口索引和名称首次出现顺序从 1 编号，各文件单独映射。回放时间以 2000-01-01 UTC 为合成起点，实时帧使用原有纪元时间。混合时间源必须指定 `--clock virtual_ms` 或 `--clock realtime_ns` 分开导出。零实时戳、时间倒退或无效帧会终止导出。目标文件均不允许覆盖。

原始 CSV 和无损 gzip 用于复核。分析格式存在时间精度、通道名、Linux 标志和 DLC 表示差异。经典 CAN 超出 8 的原始 DLC 在分析格式中按有效长度表示。ASC 错误帧只保留错误标记和通道等信息，不保留错误掩码和负载。

## 远程下载

[下载工具](../../tools/fetch_recording.py)使用 [Paramiko SSHClient](https://docs.paramiko.org/en/stable/api/client.html)，依赖上面的 Python 环境。由部署方提供受限的只读 SFTP 账号和经独立渠道核对的主机公钥文件。车端应用没有新增监听端口。推荐将已完成文件发布到隔离的只读目录，保持原采集目录 0700。示例主机和文件名需替换为实际值。

```sh
python3 tools/fetch_recording.py logs.example.invalid /exports/ncu-event-123-100-manual.csv.gz \
  ./incident.csv.gz --user reader --known-hosts ./known_hosts --key ./reader.key
```

仅接受绝对路径下的事件包、已关闭归档段及压缩的循环段，单文件上限 4 GiB。拒绝未知主机、末级符号链接、路径回退和已有目标。核对传输长度、远端大小和修改时间、CSV 表头，压缩文件另读至结尾验证 gzip 校验。上游必须保证文件已关闭且不可变。下载后权限为 0600，gzip 本身不提供加密。
