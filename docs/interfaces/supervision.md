# 运行监控、总线恢复与存储恢复

## 本地复现

```sh
./dist/tbox < tests/fixtures/supervision.in
tools/test-vcan.sh ./dist/gateway
```

[回放输入](../../tests/fixtures/supervision.in) 使用虚拟毫秒时钟。预期 B 口状态依次为 BUS_OFF、SETTLING、ONLINE。读故障 E1000B 应看到状态由 21 变为 20，最终 SELFTEST PASS。最后一次推进 5000 ms 也会触发车速过期。

[隔离测试](../../tools/test-vcan.sh) 需要当前用户可以非交互调用 sudo，内核提供 vcan、can_raw 和 can_isotp，系统安装 iproute2 和 util-linux。脚本在独立网络和挂载命名空间内创建 vcan0 与 vcan1，再降权到调用者运行 [Python 集成测试](../../tests/integration/test_vcan.py)。进程退出后释放命名空间。如果已有两条独占的测试接口，可以直接使用 `python3 tests/integration/test_vcan.py ./dist/gateway`。该测试会在虚拟总线上注入错误帧。

## CanSM 与诊断

[SocketCAN](../../Project/Platform/Linux/can/socketcan.cpp) 分别监听两端的 CAN_ERR_BUSOFF 和 CAN_ERR_RESTARTED。A 口负责车辆输入，B 口仅负责转发。物理控制器的重启动作属于驱动或系统配置，本程序只在虚拟接口验证状态处理。参见 [Linux CAN 错误处理](https://docs.kernel.org/networking/can.html)。

| 状态或输入 | 转发、采集与恢复 |
|---|---|
| A 口 Bus-Off | 禁止 A 到 B 转发和 A 采集，重置总线诊断会话。原有样本仍按年龄过期 |
| B 口 Bus-Off | 禁止转发，保留 A 口采集。匹配帧计入 blocked，不清除既有 TX 故障 |
| 收到重启事件 | 进入 100 ms 观察期。期间再次 Bus-Off 则返回故障态，必须等下一次重启通知 |
| 观察期结束 | 清除当前总线故障，保留历史。恢复后仍服从休眠和路由组策略，不重发旧帧 |
| `BUSES` | 查询两端状态和 Bus-Off 次数。连续重复 OFF 不重复计数 |
| `BUS B OFF`、`BUS B RESTARTED` | 回放专用，也支持 A 口。实时控制端拒绝这两条命令 |

启用 `NCU_BACKEND=vcan NCU_ISOTP=1 ./dist/tbox` 或 `NCU_VCAN=1 NCU_ISOTP=1 NCU_BACKEND=service ./dist/tbox` 后，[CanTp 适配器](../../Project/Platform/Linux/can/cantp.cpp) 通过 [Linux ISO-TP](https://docs.kernel.org/networking/iso15765-2.html) 在 vcan0 接收 0x7E0、回复 0x7E8。使用标准 11 位 ID 和普通物理寻址。分段、流控及重组由内核处理，这两个 ID 从普通路由计数中剔除。每次处理一个完整 PDU，超过 128 字节的请求丢弃并计入 tp_errors。发送成功只表示内核已接受数据。逻辑休眠或 A 口不可用时不回复应用 PDU。默认关闭 ISO-TP。

## WdgM 与进程资源

- `HEALTH` 显示周期数、超限次数、当前超限状态、最大间隔毫秒数、日志丢弃、ISO-TP 收发异常和内存日志覆盖次数。回放的 TICK 不会伪造实时监控数据。
- `RESOURCES` 查询进程累计 CPU 微秒、最大常驻内存 KiB 和工作目录文件系统剩余 KiB。系统查询失败时省略对应字段。
- `TRACE` 读取最近 32 次故障变化，按时间排序。仅有故障位、相对时间和当前状态，重启后清空。读取不删除记录。
- `NCU_LOG_DIR` 可指定实时模式专用的私有目录，要求当前用户拥有且组和其他用户无权限。请使用独立空目录。文件锁防止多实例同时写入。64 条有界队列交给专用线程处理。故障发生记录 WARN，恢复记录 INFO，单文件达到 64 KiB 前轮转，仅保留 faults.log 和 faults.log.1。队列满或写失败增加 log_drops，不影响 Dem。正常退出排空，异常退出可能丢失尚未写出的日志。

[WdgM](../../Project/BSW/System/wdgm.cpp) 监督 50 ms 事件循环。间隔大于 250 ms 记录 E1000C，连续三次间隔正常才解除。全部时间参数是台架选择。完全卡死时进程无法自行上报故障，需要外部监督。常驻进程使用 [systemd 看门狗](https://www.freedesktop.org/software/systemd/man/latest/sd_watchdog_enabled.html) 的环境参数，超时最小为 1 s。仅在完成调度、存储和响应且监测健康后发送心跳，目标间隔为外部超时的三分之一。启动和停止时分别通知 READY 和 STOPPING。可在已有服务单元中采用以下配置，按部署路径修改 ExecStart。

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
2. 将 .pending 原子替换为主文件，再次同步父目录。两次目录同步均在事件循环线程内完成，时延需要在目标介质测量。
3. 重启时不读取未发布的随机临时文件。若有 .pending，校验其保护块、队列格式以及主文件的保护块和队列格式。末序号或已确认进度倒退时拒绝恢复。RTE 成功恢复待提交的诊断记录后才发布主文件。
4. 无效数据或错误密钥会阻止启动。请保留现场文件，核对密钥、目录权限和备份。序号检查不能防止整套存档回滚。台架验证使用合成中断状态，真实断电一致性还要验证设备写缓存和文件系统行为。

## 调度策略

实时后端可选 `NCU_CPU`，只接受进程原有亲和掩码内的单个 CPU 编号。可选 `NCU_RR_PRIORITY` 使用 [SCHED_RR](https://man7.org/linux/man-pages/man7/sched.7.html) 1 至 99。两项都默认关闭，配置或权限错误会在 READY 之前终止启动。调度策略仅设置到当前事件线程，日志和云通信线程已提前创建。启用 RR 前应在独立台架验证 CPU 预算、权限限制和其他线程的调度余量。

控制端 `SCHED` 返回当前 CPU、内核策略编号、优先级、最近及峰值唤醒延迟（late_us、peak_us）和 skipped。延迟以最早待处理的 50 ms 节拍为基准，timerfd 一次读出 N 个节拍时 skipped 增加 N−1。WdgM 继续独立检查完成周期间隔。该测量包含事件排队和处理时间。文件同步仍可能阻塞事件线程。
