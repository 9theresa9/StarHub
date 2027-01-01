# CAN 路由与信号采集

## 三总线实验

按[快速开始](../../README.md#快速开始)校验并解包 `d3bd4b0` 产物后，在项目根目录使用 [central.routes](../../tests/fixtures/central.routes)。旧基线 `f100865` 不读取 `NCU_ROUTES`。

```text
BUS A vcan2
BUS B vcan0
BUS C vcan1
COLLECT A
ROUTE A 321 4 DRIVE BC
ROUTE B 125 2 BODY A
ROUTE C 126 2 ENERGY B
```

```sh
NCU_ROUTES=tests/fixtures/central.routes NCU_SIGNALS=tests/fixtures/passenger.signals \
  "$STARHUB_BIN/gateway_core" <<'INPUT'
CAN A 321#100EFFF6
SIGNAL Motion.Speed
BUS B OFF
CAN A 321#100EFFF6
BUS B RESTARTED
TICK 100
CAN B 125#0011
CAN C 555#
STATUS
INPUT
```

第一帧预期发送 B、C 两份，读出车速 36。B 下线后第二帧只发 C，仍更新样本。重启稳定后允许 B 向 A 转发 125。最后的 555 无许可。预期 `rx=4`、`tx=3`、`unmatched=1`、`collected=2`，成功发送四份副本。用 `tbox` 执行同一输入并加上 `BUSES`、`ROUTES`、`SELFTEST` 可观察逐通道结果。`gateway_core` 还支持 NETWORK 和 NM，参见[扩展实验](gateway-extensions.md)。

## 文件语法与失效行为

- `NCU_ROUTES` 指向不超过 65536 字节的普通文件。每行一条声明，允许空行，不接受注释、额外字段或 NUL。配置无效时整个启动失败。服务模式支持同接线的[版本化热更新](gateway-extensions.md#重载与失效)。
- `BUS <字母> <接口>` 声明唯一的 A 至 H 和唯一的 Linux 名称。接口名长 1 至 15 字节，只允许 ASCII 字母、数字、下划线和连字符。引用必须在声明之后。回放无需创建网卡，在线发送保留虚拟网络设备校验。
- `COLLECT <源>` 每个源最多声明一次，无声明则显式策略只转发。加载单个[DBC 或 NCU2 矩阵](vehicle-profile.md#导入车型-dbc)可用 `NCU_SIGNALS`。多个采集源必须逐一设置 `NCU_SIGNALS_A` 至 `NCU_SIGNALS_H`，不可混用两种形式。矩阵独立解码，转发许可只由路由规则决定。
- `ROUTE <源> <ID> <DLC> <组> <各目标字母>` 精确匹配源和三位十六进制 ID，范围 000 到 7FF，长度字段填写十进制有效字节数，经典 CAN 使用 0 至 8，组必须为 DRIVE、BODY 或 ENERGY。`BC` 表示分别发 B、C。禁止重复源和 ID、重复目标、自环以及考虑 ID 改写后的跨通道环路。不同 ID 可以双向。按 ID 检查环路时忽略组开关及长度，避免开关变化引入回路。
- 不设置任何表时保留 A/vcan0 到 B/vcan1 的合成白名单及 A 采集。只设置信号表时保留旧版的采集行为，撤销默认转发。显式路由表整体替换默认许可，与信号表加载顺序无关。
- 每个 CAN 通道一个 RAW 套接字，关闭自身回收。每个输入只执行一次规则，目标帧不会作为新输入递归转发。连续的 A→B、B→C 仅适用于分别从 A、B 收到的帧。同一帧同时发 B、C 需要写 `BC`。配置检查只能覆盖本进程，外部网桥或其他节点的重发环路需要全车拓扑审查。
- 默认处理经典标准数据帧，接口和规则同时显式声明才转发 FD。扩展帧和 RTR 仍不转发，独立记录仪可以采集。本地 ISO-TP 缺省使用 A 和 7E0、7E8，可用 `ISOTP H 710 718` 更换通道及地址。所选通道的诊断标识符必须独占。

## 按 DBC 报文名配置白名单

以下示例需要包含此功能的 `gateway_core` 或 `tbox`，旧版 `d3bd4b0` 产物仍使用上面的数字规则。将 `STARHUB_BIN` 指向新版程序目录，在仓库根目录执行。

```sh
NCU_SIGNALS=tests/fixtures/whitelist.dbc NCU_ROUTES=tests/fixtures/whitelist.routes \
  "$STARHUB_BIN/gateway_core" <<'INPUT'
CAN A 321#100EFFF6
SIGNAL Motion.Speed
CAN A 322#01
SIGNAL Energy.Charging
CAN A 323#FF
STATUS
INPUT
```

[白名单](../../tests/fixtures/whitelist.routes)中的 `ROUTE A @Motion DRIVE B TO=331` 从 [DBC](../../tests/fixtures/whitelist.dbc) 取出十进制 ID 801 和长度 4，等价于 `ROUTE A 321 4 DRIVE B TO=331`。只输出一次 `TX B 331#100EFFF6`。车速读数为 36，充电信号读数为 1。322 只采集，323 未匹配，均不转发。

- `@报文名` 区分大小写，替代 ID 和字节数。单文件提供共享目录，按通道绑定时只查源通道。命名规则只接受经典 CAN 输入。新旧规则共用 256 条上限、组许可、改写、限速和环路校验。同源同 ID 不能重复授权。
- 仅作白名单目录时，使用单文件 `NCU_SIGNALS` 和显式 `NCU_ROUTES`，省略 `COLLECT`。按通道设置 `NCU_SIGNALS_A`、`NCU_SIGNALS_C` 表示显式绑定采集源，策略中必须分别声明 `COLLECT A`、`COLLECT C`。缺失时拒绝启动，避免通道拼错或漏配导致采集静默停用。
- 没有 `SG_` 的 `BO_` 仍可按名授权转发，包括 DLC 为 0 的报文。此类报文只进入目录，即使配置了 `COLLECT` 也不计入 `collected`。
- 仅加载 DBC 时撤销合成转发许可。显式策略未列出的帧默认不转发。缺少目录、未知名称或规则冲突会拒绝整张表。
- 服务的 `CONFIG RELOAD` 使用启动时固定的目录。无效候选保留原表。命名规则的活动快照绑定目录中的通道、名称、ID 和长度，重启时不一致则拒绝恢复。更换 DBC 需重启，变更映射时应使用独立的 `NCU_ROUTE_STATE` 路径。纯数字规则沿用原快照格式。

## 两套计数口径

|指标|含义|
|---|---|
|rejected|不支持的输入，或回放向未配置接收任务的纯出口注入。未声明通道在文本入口即被拒绝，不计 rx|
|unmatched|有接收任务但没有路由，且没有矩阵命中|
|observed|无转发许可但命中采集矩阵，包括解码长度异常，或接收有效管理心跳。没有即时转发尝试|
|bad_length|有许可规则，输入长度不符合路由声明|
|blocked|存在匹配规则且长度正确，电源、组、控制器、网络状态或限频阻止即时发送|
|tx、tx_fail|按输入计数。任一尝试失败归入 tx_fail，否则至少一份成功归入 tx。部分出口被禁止而其他出口成功，归入 tx|
|collected、decode_errors|独立计量矩阵匹配并解码的帧、采集长度不符的帧。信号越界见 SIGNAL 质量及车辆 invalid，不能用 collected 推断物理值有效|
|BUSES|每条总线状态和 Bus-Off 次数，sent_X、errors_X、inhibited_X 按出口副本累计。失败只由同一出口后续成功发送解除|
|METRICS|事件耗时、RAW 接收溢出、发送采样数、提交与控制队列。只在 service 模式查询|

守恒关系为 `rx = rejected + unmatched + observed + bad_length + blocked + tx + tx_fail`。采集统计和出口副本不再相加。纯发送端不订阅普通数据，内核过滤前的总线流量不包含在 rx 中。`TX DOWN` 为台架全局发送失败注入。总线离线走策略禁止，不伪造发送错误。

## 多总线采集实验

在配置中声明 `BUS A vcan0`、`BUS H vcan7`、`COLLECT A` 和 `COLLECT H`，每条各占一行。生成器 JSON 的 `collect` 可写成 `["A", "H"]`。按来源直接绑定 DBC，或绑定转换后的 NCU2。相同的 ID 和信号名可以出现在两份表中。车速、SOC 和充电等角色各自只能有一个发布源，其他同名观测值可绑定到 `raw`。

多表查询须写 `SIGNAL A:Motion.Speed` 或 `SIGNAL H:Motion.Speed`。控制器离线时本口返回 `OFFLINE`，恢复稳定后为 `MISSING`，收到新样本才恢复有效。另一通道的样本不会被清除。[最小入口回放](../../tests/integration/test_core.py)用相同 ID 321 分别读出 36 和 7，并覆盖矩阵缺失及混用两种配置的拒绝路径。
