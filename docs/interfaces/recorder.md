# 整车 CAN 原始记录仪

## 开始记录

准备好 Linux 已启用的 SocketCAN 接口和有足够空间的专用存储。用 GitHub 编译产物启动独立记录服务。以下示例选择归档模式，保留每个分段。

```sh
install -d -m 700 "$HOME/ncu-can"
NCU_BACKEND=service NCU_RECORD_DIR="$HOME/ncu-can" NCU_RECORD_FILES=0 ./dist/tbox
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

离线回放无需 CAN 网卡，使用 `NCU_RECORD_DIR="$HOME/ncu-can" NCU_RECORD_FILES=0 ./dist/tbox < tests/fixtures/tbox.in`。回放同步写入，接收帧在过滤前记录，模拟发送成功另记 TX。服务模式的台架注入与实车来源可按 ifindex 区分。整车采集期间应避免注入台架命令。
