# 网关端口、启动与故障实验

本页按验证分支 `d3bd4b0` 说明端口恢复。先按[快速开始](../../README.md#快速开始)核验 REVISION 和 SHA256SUMS，沿用同一终端的 `STARHUB_BIN`。以下示例仅用于隔离台架。

## 从一份配置启动

从仓库根目录运行，先读[三总线路由](../../tests/fixtures/central.routes)和[回放配置](../../config/replay.profile)。

```sh
printf 'CAN A 321#100EFFF6\nSIGNAL Motion.Speed\nCAN B 125#0011\nSTATUS\n' |
    NCU_PROFILE=config/replay.profile "$STARHUB_BIN/gateway_core"
```

期望第一帧按 B、C 顺序各转发一份，独立信号查询得到 36。第二帧从 B 转发到 A。将文件中 `NCU_ROUTES` 拼成 `NCU_ROUTE`，预期启动失败。直接设环境变量也可沿用旧入口。

| 入口 | 装配及所有权 |
|---|---|
| gateway_core | main → System/core → Profile → GatewayPath → replay_gateway 或 serve_gateway。只识别 BACKEND、ROUTES、SIGNALS，实际键都加 NCU_ 前缀 |
| tbox | main → System/ecum → read_settings → SettingsReader → Profile → 恢复存储 → Runtime → serve。服务模式按配置装配各端口 |
| gateway_sample | main → System/sample → Profile → DeviceInput。只消费 NCU_INPUT |

[Profile](../../Project/Platform/Linux/os/profile.cpp) 只在启动时读取一次，使用普通非空文件，最大 64 KiB，拒绝末级符号链接。每行一个 `NCU_KEY=value`，允许空行、行首 # 注释及 CRLF。值直接传给对应选项，路径相对于进程工作目录。文件中不能嵌套 PROFILE、复制键、填写空值、使用制表符、添加首尾空格或包含 NUL。文件与环境同名即冲突。当前入口未消费的文件键会拒绝启动。环境中的无关键沿用原有兼容行为。文件中仅保存凭据路径。CONFIG RELOAD 只重读路由文件，修改启动项需重启进程。

## 收发失败时发生什么

```mermaid
flowchart TD
  E[epoll 就绪] --> P[FramePorts 按描述符选择绑定]
  P --> R[驱动 receive]
  R -->|数据帧| V[覆盖来源并隔离诊断 ID]
  V --> G[GatewayPath]
  G --> D[PduR 遍历许可出口]
  G --> C[Com 或 Database 采集]
  D --> S[CanIf → FramePorts → 驱动 send]
  R -->|控制器事件| B[CanSM]
  R -->|读超时、离线、I/O 错误| X[暂停本通道并撤销相关周期样本]
  X --> T[单调时钟推进退避]
  T --> A[恢复 epoll 监听]
  A --> E
```

| 检查点 | 原行为 | 验证分支实现与观察方法 |
|---|---|---|
| 驱动装配 | 仅检查描述符有效性 | 核对 O_NONBLOCK、FD_CLOEXEC、发送和 FD 能力。能力不足直接拒绝整套配置 |
| 读取错误 | CAN 可能抛异常，UDP 会把系统错误计为坏包 | 暂无数据直接返回。格式错误累加 port_invalid，拥塞累加 port_busy。超时及离线计入 port_faults 和对应分类。发送失败不自动重放 |
| 接收恢复 | 无独立退避 | 读硬错误触发 EPOLL_CTL_DEL，暂停期该口也拒绝帧发送。100、200、400 毫秒依次翻倍，最高 5 秒。EPOLL_CTL_ADD 后 rx_probing 为 1，此时只恢复监听，下一次驱动返回帧或控制器事件才累加 rx_recovered。计数名追加下划线和通道字母 |
| 周期缓存 | 按固定容量扫描 | 配置阶段记录有效目标、NM 通道、周期槽号。准备阶段将周期槽绑定到表内节点。首个可投递出口才改写载荷。控制器掉线或端口暂停时撤销相关周期副本 |
| 退出 | 若复用 Runtime，回调可能引用已释放对象 | 控制连接、CAN 端点、日志与记录仪在释放前解除运行时回调。后台线程按所属模块退出 |

[端口测试](../../tests/unit/test_ports.cpp) 用 eventfd 注入离线与超时，检查 99、100、299、300 毫秒时的就绪集合和 B 通道可用性。[策略测试](../../tests/unit/test_policy.cpp) 输入逆序出口 CB，检查按 B、C 投递及故障后无旧样本重放。Bus-Off 仍须控制器发出 RESTARTED 并经过稳定期。普通超时恢复原描述符。对报告离线且明确支持重建的驱动，后台线程使用启动时复制的配置重新打开，事件线程检查能力后再换入，并重置关联的诊断会话。`reopens_B` 统计换入，`reopen_errors_B` 统计失败。设备名及权限策略保持不变，不扫描替代设备。记录仪的旁路套接字不参与此恢复流程。暂停期间内核队列可能积压或丢帧。epoll 本身失效仍会上抛。未验证实车恢复时间。

## 多 ECU 只读诊断

```text
BUS A vcan0
BUS B vcan1
DIAG A 1001 700 708 35101
TARGET A 1003 710 718 35101
DIAG B 1002 700 708 35102
```

配置经 RouteTable 校验后，CanEndpoint 为每个 DIAG 监听端口装配独立的 Relay。回环测试仪 → TCP 激活 → DiagnosticRelay 核对地址和只读请求 → Linux ISO-TP → 虚拟 ECU → 核对响应服务与 DID → 原连接。每条链路各有一个连接、一个在途请求和独立期限。每条最多占用一个监听、一个连接、一个 ISO-TP 描述符。DIAG 与 TARGET 共用最多八条映射。DIAG 端口各自唯一，TARGET 必须跟随同总线、同端口的 DIAG，共用其测试仪、激活状态与单个在途槽。ECU 逻辑地址各自唯一，测试仪地址不可充当 ECU。同总线请求和响应 ID 互斥，不同总线可以复用。配置热切换不得调整链路或顺序。只支持按逻辑地址选择单一目标，未实现功能寻址。

[生成器](../../tools/gateway_config.py) 对单个和多个 ECU 均使用 diagnostics 列表。以上示例对应 `"diagnostics": [["A",4097,1792,1800,35101],["B",4098,1792,1800,35102]], "targets": [["A",4099,1808,1816,35101]]`。[vcan 集成测试](../../tests/integration/test_vcan.py) 检查跨目标拒绝、两条链路同时在途、逆序应答和分端口计数。METRICS 保留合计 diag_timeouts 和 diag_rejected。

## Linux 服务与审计

[systemd 示例](../../config/systemd/starhub.service) 引用[本机配置](../../config/systemd/service.profile)。部署约定为专用账号和组 starhub、程序 /opt/starhub/tbox、配置 /etc/starhub/service.profile。只允许 AF_UNIX，同 UID 的一个控制客户端可接入抽象套接字 starhub-bench。服务不启用 CAN、以太网、云通信或持久化发件箱。将它用于其他场景前应重新评估地址族、目录和设备访问权限。32 个任务、128 个描述符和 256 MiB 内存都是示例上限，需以目标环境压测修订。未安装或启动服务。

设置 NCU_LOG_DIR 后，故障边沿、本机维护审计和模块事件共用 64 槽有界队列。后台线程写入 faults.log、audit.log 和 modules.log，各保留 64 KiB 主文件和一份轮转。六份正常日志文件总计最多 384 KiB。模块状态切换立即投递，持续异常期间数值变化按模块每秒至多投递一次，METRICS 的 log_limited 统计被限流的采样。队满或写失败时 HEALTH 中 log_drops 增加。审计只含单调毫秒、级别、操作和接受结果。routes 与 key 表示候选表或密钥安装结果，certificate_request 仅表示已接收换证请求，最终状态另查 CERT。审计没有逐条 fsync、持久补偿或防篡改保证，不能用作合规审计凭证。

[服务测试](../../tests/integration/test_native.py) 检查同版本重载拒绝、递增版本接受、缺少密钥配置时拒绝、轮转与权限。[以太网实验](../interfaces/ethernet.md) 覆盖回环订阅。[Linux NCU 验证记录](review.md)已列出慢盘注入、混合负载和双 vCAN P99。未在实体硬件上测量故障恢复时延。
