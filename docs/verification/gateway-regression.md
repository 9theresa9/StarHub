# 网关回归与复现实验

本页保留 2026-12-31 的历史测量。后续改动见[调度和端口回归](gateway-scheduling.md)，当前验收以 [d3bd4b0 验证记录](review.md)为准。

2026-12-31，Linux x86-64 工作区台架。正式验收以 Linux NCU 对相同源码的构建和测试为准。手写 CP 风格的分层与启动链见[网关模板](../architecture/gateway-template.md)。[接口迁移](../interfaces/migration.md)列出旧环境需调整的配置。

## 改动与验证入口

| 问题 | 处理 | 验证 |
|---|---|---|
| 业务节拍可能长于周期规则的有效期 | 路由单独使用单调时钟绝对期限，错过的周期只发送一次，保持原始相位 | [策略测试](../../tests/unit/test_policy.cpp)将时间直接推进至 36 ms，核对漏发 2 次、峰值迟到 26 ms、下次期限 40 ms |
| 心跳和定时转发未纳入统一出口统计 | 在实际投递处更新出口计数。E10004 只在所有失败出口各自恢复后解除 | [网关单测](../../tests/unit/test_gateway.cpp)检查部分失败，[产品回放](../../tests/integration/test_routes.py)覆盖心跳及周期失败恢复 |
| 多条总线上的同名信号容易混用 | 每个采集源独立绑定矩阵。多源查询使用通道前缀，业务角色只允许一个发布源 | [最小入口](../../tests/integration/test_core.py)和产品均检查同 ID 同名信号、缺表及角色冲突 |
| 离线样本残留，扩展通道缺少诊断 | 离线撤销受影响的样本和周期缓存。A 至 H 单独记录故障 | 产品回放检查 OFFLINE、恢复后 MISSING 和新样本 VALID，核对 32 位故障掩码、重启后历史和清除 |
| 热更新后重启可能误用磁盘候选 | 在维护线程检查兼容性、准备缓存和发布快照，主线程切表 | [路由测试](../../tests/integration/test_routes.py)覆盖重复启动、降版、损坏和重启。[写盘测试](../../tests/integration/test_pressure.py)分别注入文件及目录同步错误 |
| 验签排队或试运行期间静止条件变化 | 升级流程在受理、异步完成、运行与确认时检查车辆状态 | [状态机](../../tests/unit/test_update.cpp)检查迟到结果。[下行测试](../../tests/integration/test_commands.py)分开验证持续零速时取消和零速过期后自动终止 |

## 周期与压力

在 `service` 模式使用 `BUS A a`、`BUS B b` 和 `ROUTE A 100 1 BODY B EVERY=10 TTL=30`。分别设置 `NCU_TICK_MS=50` 和 `10`，每次注入 `CAN A 100#01`，等待 117 ms 后读取 `NETWORK`，各做三次。两组累计 `periodic` 均为 2、4、6，`expired` 均为 1、2、3，`missed=0`。峰值迟到分别为 1 ms 和 0 ms。每次输入的即时副本单独计数。此实验观察空闲主机的短窗口，不能据此保证唤醒上界。

在只链接测试程序的 fsync 包装器中暂停检查点，同步向 DoIP 连接发送 2048 份请求和一个未完成报文，客户端延迟读取。两条 UDP 回环通道按每批 32 帧、共 64 批发送序号，再加一帧触发采集。接收端逐字节核对，2049 帧一致，`tx_fail=0`，`tunnel_invalid=0`。前 2048 帧从测试进程发出至收到的 P50、P95、P99 和最大值依次为 119、203、354、685 µs。用户态转发峰值 25 µs，事件处理峰值 96 µs，存储峰值 2，超时 1 次，确认等待峰值 2068086 µs。释放前未收到成功回复。UDP 接收验证不覆盖内核 CAN 丢帧通知。

## 本机控制接口

[测量脚本](../../tests/integration/latency.py)逐条注入、接收 TX、等待 OK 并确认上传。两种配置各 500 条，接收、转发、确认均为 500，队列丢弃和监督跳拍均为 0。[原始汇总和程序校验值](gateway-ipc.jsonl)用于定位这次测量。单位为微秒。

| 配置 | TX P50 / P95 / P99 / 最大 | OK P50 / P95 / P99 / 最大 | 含 ACK 的事务每秒 | 进程峰值 RSS KiB |
|---|---|---|---:|---:|
| 无持久化 | 38 / 53 / 66 / 423 | 47 / 64 / 80 / 434 | 10949.79 | 18048 |
| 加密持久化 | 53 / 102 / 190 / 559 | 2055 / 2656 / 4599 / 7234 | 235.43 | 18048 |

该测量包含进程调度和本地套接字开销。与[历史基线](four-stages.md)的运行环境、负载和文件系统缓存可能不同，不计算优化百分比。

## 历史回归范围

当时最小网关 12 组、完整产品 28 组 CTest 通过。增加 UDP 压力路径后另行复测 pressure。独立 D-Bus 模拟 BlueZ、记录仪格式往返与本地 SFTP 测试通过。记录仪负例中客户端会拒绝未知主机密钥并关闭连接，服务端可能打印连接重置。两份 DBC 矩阵和一份 ARXML 路由生成结果与仓库样例逐字节相同。

## 用验证分支产物复核

以下命令使用[快速开始](../../README.md#快速开始)解包的 `d3bd4b0` 及对应测试脚本。需要同版本运行库与测试依赖。故障注入程序 `test_slow_io` 不随程序包分发。服务器本地和 CI 均可在启用测试的完整产品构建中通过 `pressure` 用例运行它。

```sh
python3 -B tests/integration/test_core.py "$STARHUB_BIN/gateway_core"
python3 -B tests/integration/test_routes.py "$STARHUB_BIN/tbox"
python3 -B tests/integration/test_commands.py "$STARHUB_BIN/tbox"
python3 -B tests/integration/latency.py "$STARHUB_BIN/tbox"
```

上述历史测量未覆盖的传输裁剪、隔离 vcan / ISO-TP、VLAN、gPTP 观测、Sanitizer 和 Helgrind 已由 [Linux NCU 53018623080](review.md)执行。未验证实车 DBC、物理控制器、真实掉电、分区刷写或持续满载下的最坏时延。
