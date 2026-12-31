# 周期调度与端口失效回归

下表保留[上一轮合成台架程序](gateway-regression.md)的复现结果及新版通过判据。旧程序与 [IPC 记录](gateway-ipc.jsonl)的摘要已核对。验证分支 `d3bd4b0` 已通过 [Linux NCU](review.md)，包括最小网关与产品回放。

## 一、三个旧程序复现

| 用例 | 旧程序观测 | 新版通过判据 |
|---|---|---|
| A 口采到零速，释放 NM，30 ms 进入 PREPARE，40 ms 进入 SLEEP | SIGNAL 为 OFFLINE，STATUS 仍为 0，OTA BEGIN 进入下载。唤醒后未采样就恢复 VALID | 车辆速度为 -1，在途升级取消，拒绝开始升级。主动请求或其他节点唤醒后质量为 MISSING，收到有效零速后才可升级 |
| MIN=10 EVERY=10，0 ms 输入，直接跳到 19 ms，再推进到 20 ms | 19 ms 和 20 ms 各发一份，间隔 1 ms | 20 ms 不能发，29 ms 才允许下一次尝试。期间新输入覆盖缓存。若 29 ms 已到 TTL 则撤销 |
| 启用一个 NM 通道，缓存一个周期帧，同毫秒注入 100 个无关帧 | 两次 NETWORK 查询的 scans 从 1 变成 102 | 两次 scans 相同，心跳、释放、唤醒和控制器切换仍正确 |

[产品回放](../../tests/integration/test_routes.py)和[最小入口](../../tests/integration/test_core.py)分别覆盖这两条调用链。旧程序在这些新增断言上失败符合预期。不要用旧程序的测试通过数验收当前工作区。

## 二、事件到 runnable

```mermaid
flowchart TD
  E[epoll 就绪] --> T[Scheduler 检查单调毫秒]
  T --> D[先处理到期任务]
  D --> F[FramePorts 限量读取]
  F --> P[GatewayPath 分别调用 PduR 转发和信号采集]
  P --> R{车辆角色发生变化或收到失效事件}
  R -->|是| A[结束本批，运行产品任务]
  R -->|否| G[检查路由期限与读取预算]
  G -->|预算允许| F
  G -->|让出| B[按 scope 调度]
  A --> C[Cycle 提交和监督]
  B --> C
```

[Scheduler](../../Project/RTE/scheduler.cpp)管理同毫秒合并、周期上报和业务唤醒标志。[Runtime](../../Project/RTE/runtime.cpp)先处理通道恢复和到期路由。`RunScope::routing` 允许跳过重复的产品任务，已请求的业务调度优先。Linux 接入真实 BLE、调制解调器或通信客户端时保守运行产品任务，以便消费回执。回放逐条处理，首条有效输入运行完整调度，同刻纯路由输入保留 RTE 给出的最小范围。已推进时间的 TICK 不重复释放任务，见[调度计数测试](../../tests/unit/test_bench.cpp)。`Cycle::finish` 按原有顺序检查监督、提交快照、放行持久化回复，最后完成健康监督。

## 三、帧路径与性能观测

两个 Linux 入口共用 [FramePorts::drain](../../Project/Platform/Linux/can/frame_port.hpp)。[台架配置](../../Project/Config/schedule.hpp)默认每个端口一次就绪最多 8 帧、200 µs，且在下一单调毫秒边界前停止追加读取。至少尝试一次，预算在帧间检查，单次驱动调用可能超出预算。遇到控制器事件或到期路由先交还循环。产品还会在车辆样本交付时结束本批。

- `METRICS` 的 `frame_batches` 统计非空批次数，`frame_batch_peak` 为最大批量，`routing_only` 是实际省略完整业务遍历的次数。`dispatches` 与接收帧数独立。
- [压力测试](../../tests/integration/test_pressure.py)同时覆盖慢盘、DoIP 慢读及 2049 帧顺序核对。普通主机走 UDP，隔离命名空间走 vcan。记录丢失、P99、调度跳拍、队列峰值和进程资源。对比应固定主机、配置、输入和运行次数。
- [查表测试](../../tests/unit/test_route_cost.cpp)逐个核对 2048 个标准 ID，按相同序列比较当前查表与直接索引，输出每次查询耗时和额外索引字节数。直接索引只在测试中使用。没有目标机收益数据前保留当前表结构及有界队列。

## 四、生命周期与错误处理

| 事件 | 所有者与约束 |
|---|---|
| 启动 | `RouteAlarm` 在 READY 前完成构造和首次设定。测试程序对第二次 timerfd_create 注入 EMFILE，断言退出且不发布 READY |
| 设备异常 | [FramePorts](../../Project/Platform/Linux/can/frame_port.cpp)把收发端硬错误转为暂停边沿。忙和格式错误只计数。重新挂接后第一次成功收发复位退避，沿用 `rx_recovered_X` 字段。该恢复不能解除 Bus-Off |
| 通道失效 | `GatewayPath` 撤销该来源的角色、矩阵和周期副本，重置关联诊断会话。`BUSES` 分开报告控制器状态和有效通信许可。未声明的转发路径仍默认拒绝 |
| 应用授权 | 本地、远程与异步验签使用同一份 Conditions。独立台架的无车速例外见[命令约定](../interfaces/commands.md)。信号只在有效期内可用，状态文本及业务过期计算共用质量规则 |
| 换表 | 维护线程校验并索引候选。锁获取失败释放描述符，下次重试重新加锁。持久化成功后事件线程交换表和定时槽，退役资源交还维护线程。请求队列为本地任务、远程验签和回收各预留一个位置，结果最多两份。[状态码及恢复规则](../interfaces/gateway-extensions.md#重载与失效) |
| 停机 | 正常停机仍等待检查点和记录仪，维护线程关闭入口并排空已接收任务，超时交由原有限时停机策略处理 |

## 五、验证顺序

1. 本地运行分层和注释检查，回归生成器与监控工具，核对配置样例和文档链接。源码树分析不包含编译、链接和动态检查。
2. 查阅[本次结果](review.md)。最小网关 12/12，精简产品 5/5，独立以太网 1/1，完整产品与 ASan/UBSan 各 29/29。vcan、ISO-TP、以太网和模拟 BLE 检查均已执行。
3. 区分离线吞吐与虚拟网络时延。串行 SOME/IP 的 CI 和本地变化不一致，双 vCAN 的 P99 上升，仍需受控复测。尚未上实车，不能给出量产实时性结论。
