# 运行监控、总线恢复与存储恢复

示例沿用[快速开始](../../README.md#快速开始)中校验过的 `STARHUB_BIN` 目录。

## 本地复现

```sh
"$STARHUB_BIN/tbox" < tests/fixtures/supervision.in
tools/test-vcan.sh "$STARHUB_BIN/tbox"
```

[回放输入](../../tests/fixtures/supervision.in) 使用虚拟毫秒时钟。预期 B 口状态依次为 BUS_OFF、SETTLING、ONLINE。读故障 E1000B 应看到状态由 21 变为 20，最终 SELFTEST PASS。最后一次推进 5000 ms 也会触发车速过期。

[隔离测试](../../tools/test-vcan.sh) 需要当前用户可以非交互调用 sudo，内核提供 vcan、can_raw 和 can_isotp，系统安装 iproute2 和 util-linux。脚本在独立网络和挂载命名空间内创建 vcan0、vcan1 和 vcan2，再降权到调用者运行 [Python 集成测试](../../tests/integration/test_vcan.py)。进程退出后释放命名空间。如果已有三条独占的测试接口，可以直接使用 `python3 tests/integration/test_vcan.py "$STARHUB_BIN/tbox"`。该测试会在虚拟总线上注入错误帧。

## CanSM 与诊断

[SocketCAN](../../Project/Platform/Linux/can/socketcan.cpp) 分别监听已配置通道的 CAN_ERR_BUSOFF 和 CAN_ERR_RESTARTED。默认 A 口负责车辆输入，B 口仅负责转发。物理控制器的重启动作属于驱动或系统配置，本程序只在虚拟接口验证状态处理。参见 [Linux CAN 错误处理](https://docs.kernel.org/networking/can.html)。

下表按默认合成配置解释。A 至 H 分别记录离线 DTC，离线立即撤销本口发布的车辆样本和相关周期副本，恢复后等待新样本。多总线只抑制经过故障通道的路径，详见[路由规则](routing.md)。

| 状态或输入 | 转发、采集与恢复 |
|---|---|
| A 口 Bus-Off | 禁止 A 到 B 转发和 A 采集，重置总线诊断会话。立即撤销 A 口的车辆样本，恢复后等待新输入 |
| B 口 Bus-Off | 禁止转发，保留 A 口采集。匹配帧计入 blocked，不清除既有 TX 故障 |
| 收到重启事件 | 进入 100 ms 观察期。期间再次 Bus-Off 则返回故障态，必须等下一次重启通知 |
| 观察期结束 | 清除当前总线故障，保留历史。恢复后仍服从休眠和路由组策略，不重发旧帧 |
| `BUSES` | 查询所有通道状态和 Bus-Off 次数。连续重复 OFF 不重复计数 |
| `BUS B OFF`、`BUS B RESTARTED` | 回放专用，支持所有已声明通道。实时控制端拒绝这两条命令 |

启用 `NCU_BACKEND=vcan NCU_ISOTP=1 "$STARHUB_BIN/tbox"` 或 `NCU_VCAN=1 NCU_ISOTP=1 NCU_BACKEND=service "$STARHUB_BIN/tbox"` 后，[CanTp 适配器](../../Project/Platform/Linux/can/cantp.cpp) 通过 [Linux ISO-TP](https://docs.kernel.org/networking/iso15765-2.html) 默认在 A 映射的接口（vcan0）接收 0x7E0、回复 0x7E8。可用[端口配置](../architecture/ports.md)更换通道和地址。使用标准 11 位 ID 和普通物理寻址。分段、流控及重组由内核处理，这两个 ID 从普通路由计数中剔除。每次处理一个完整 PDU，超过 128 字节的请求丢弃并计入 tp_errors。发送成功只表示内核已接受数据。逻辑休眠或所选通道不可用时不回复应用 PDU。默认关闭 ISO-TP。

## WdgM 与进程资源

- `HEALTH` 显示周期数、超限次数、当前超限状态、最大间隔毫秒数、日志丢弃、ISO-TP 收发异常和内存日志覆盖次数。回放的 TICK 不会伪造实时监控数据。
- `RESOURCES` 查询进程累计 CPU 微秒、最大常驻内存 KiB 和工作目录文件系统剩余 KiB。系统查询失败时省略对应字段。
- `TRACE` 读取最近 32 次故障变化，按时间排序。仅有故障位、相对时间和当前状态，重启后清空。读取不删除记录。
- `NCU_LOG_DIR` 可指定实时模式专用的私有目录，要求当前用户拥有且组和其他用户无权限。请使用独立空目录。文件锁防止多实例同时写入。64 条有界队列交给专用线程处理。故障发生记录 WARN，恢复记录 INFO，单文件达到 64 KiB 前轮转，仅保留 faults.log 和 faults.log.1。队列满或写失败增加 log_drops，不影响 Dem。正常退出排空，异常退出可能丢失尚未写出的日志。

[WdgM](../../Project/BSW/System/wdgm.cpp) 监督默认 50 ms 的事件循环。完整产品在线后端可用 NCU_TICK_MS 设置 10 至 50 ms，SCHED 通过 tick_ms 返回生效值。该参数控制监督 timerfd 的唤醒周期，不改变业务截止时间和看门狗阈值。路由与管理心跳使用独立的单次绝对定时器，迟到量由 NETWORK 报告。间隔大于 250 ms 记录 E1000C，连续三次间隔正常才解除。全部时间参数是台架选择。完全卡死时进程无法自行上报故障，需要外部监督。常驻进程使用 [systemd 看门狗](https://www.freedesktop.org/software/systemd/man/latest/sd_watchdog_enabled.html) 的环境参数，超时最小为 1 s。仅在完成调度、存储和响应且监测健康后发送心跳，目标间隔为外部超时的三分之一。启动和停止时分别通知 READY 和 STOPPING。可在已有服务单元中采用以下配置，按部署路径修改 ExecStart。

```ini
[Service]
Type=notify
Environment=NCU_BACKEND=service
ExecStart=/opt/ncu/bin/tbox
WatchdogSec=3s
Restart=on-failure
RestartSec=2s
```

当前测试用本地 Unix 数据报套接字接收通知并暂停、恢复子进程。尚未验证目标机 systemd 重启、硬件看门狗或独立任务的执行预算。

## 存储提交中断

仅配置 NCU_OUTBOX 后启用。将队列文件、同名 .pending 和 .lock 后缀留给此进程，升级及回退前需停止服务并完整保存存档和对应密钥。

1. [Storage](../../Project/Platform/Linux/storage/checkpoint.cpp) 在同目录写入随机临时文件，完成文件同步后重命名为 .pending，再同步父目录。
2. 将 .pending 原子替换为主文件，再次同步父目录。常驻模式由 CheckpointWriter 执行同步。离线回放逐行提交，正常停机在停止接收后补交最后一代。
3. 重启时不读取未发布的随机临时文件。若有 .pending，校验其保护块、队列格式以及主文件的保护块和队列格式。末序号或已确认进度倒退时拒绝恢复。RTE 成功恢复待提交的诊断记录后才发布主文件。
4. 无效数据或错误密钥会阻止启动。请保留现场文件，核对密钥、目录权限和备份。序号检查不能防止整套存档回滚。台架验证使用合成中断状态，真实断电一致性还要验证设备写缓存和文件系统行为。

## 常驻停机期限

`NCU_STOP_MS` 只用于 `tbox` 的 service 与 vcan 后端，取值 500 到 60000 毫秒，默认 8000。收到 signalfd 的停止事件后启动独立看护线程，再通知 STOPPING。主循环停止接收输入，等待写线程完成当前快照，再提交并等待最后的脏快照。记录仪排空和线程析构共用剩余时间。常规运行的存储健康阈值仍为两秒，触发后停止喂狗，禁止在旧写入未完成时发起第二次写入。

超过期限或无法启动看护线程时，进程以 124 退出，不等待析构，不承诺保存未提交状态、日志和记录尾部。客户端收到断连后须先查状态再决定是否重试。文件同步前的临时版本不参与恢复，已经发布到 `.pending` 的版本在重启时校验。主文件已替换而最后一次目录同步尚未完成时，进程重启与设备突然断电的结果可能不同。目标机仍需设置外部停机超时，留出调度裕量。内核不可中断等待、线程得不到调度和事件循环无法读取停止信号都可能突破用户态期限。

## 调度策略

`METRICS` 中 `dispatches` 为实际调度次数，`coalesced` 为合并的同毫秒前置调度次数。`advance_peak_us` 记录事件开始至推进时间完成的峰值，`post_peak_us` 记录之后的输入、业务、监督、快照投递和回复处理峰值。两者可能来自不同事件，不能相加推算 `event_peak_us`，均不含 epoll 等待。


实时后端可选 `NCU_CPU`，只接受进程原有亲和掩码内的单个 CPU 编号。可选 `NCU_RR_PRIORITY` 使用 [SCHED_RR](https://man7.org/linux/man-pages/man7/sched.7.html) 1 至 99。两项都默认关闭，配置或权限错误会在 READY 之前终止启动。调度策略仅设置到当前事件线程，日志和云通信线程已提前创建。启用 RR 前应在独立台架验证 CPU 预算、权限限制和其他线程的调度余量。

控制端 `SCHED` 返回当前 CPU、内核策略编号、优先级、最近及峰值唤醒延迟（late_us、peak_us）和 skipped。延迟以最早待处理的所配置节拍为基准，timerfd 一次读出 N 个节拍时 skipped 增加 N−1。WdgM 继续独立检查完成周期间隔。该测量包含事件排队和处理时间。使用 METRICS 对照存储峰值、事件耗时与 RAW 转发采样，见[测量边界](../verification/gateway-lab.md)。
