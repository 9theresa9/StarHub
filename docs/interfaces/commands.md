# 统一下行业务

示例沿用[快速开始](../../README.md#快速开始)中校验过的 `STARHUB_BIN` 目录。

[统一通信接口](communication.md)的可选扩展。T-Box 发起轮询，已认证的对端可以在本次轮询中返回一条命令。HTTPS、MQTTS 和 BLE 使用同一套业务消息和授权逻辑。现有服务端无需改变上报回执。未配置 `NCU_COMMANDS` 时不发起轮询。

## 选择权限

先按[云端配置](cloud.md)或 [BLE 配置](ble.md)准备已有通信会话。按设备设置最低必需权限，例子启用只读查询。

```sh
export NCU_COMMANDS=read
"$STARHUB_BIN/tbox"
```

另一终端运行 `printf 'COMM\nCOMMANDS\nSTATUS\n' | python3 tools/bench.py`。本机台架只能查看命令处理进度，不接受直接注入 CMD。已有本地传感器模拟、诊断和 OTA 台架入口仍须限制访问。

| 配置 | 允许操作 |
|---|---|
| 未设置 | 只运行原有通信会话 |
| read | 车辆、行程、故障、参数和升级状态查询 |
| manage | 在 read 基础上设置行驶上报周期，协调本地 OTA 事务 |
| bench | 在 manage 基础上开启模拟寻车。启用网关总线时拒绝该配置 |

对端具有配置范围内的全部权限。HTTPS 需要受信服务端，MQTTS 需要限制设备 ack 主题的发布者，BLE 需要可信配对设备和独立会话密钥。不同业务接收方不能共用队列或密钥。当前策略按进程配置，不区分手机用户、云端运维账号或车主角色。

## 通信示例

每次轮询使用新生成的 32 位小写十六进制请求 ID。以下 idA、idB、idC 为示意。每对请求与应答使用同一个 ID。实际消息无换行，字段间只有一个 ASCII 空格。

| T-Box 发出 | 对端应答 |
|---|---|
| `NCU1 car01 idA POLL 0 NONE` | `NCU1 car01 idA CMD 1 GET CONFIG` |
| `NCU1 car01 idB POLL 1 OK CONFIG report_ms=10000` | `NCU1 car01 idB CMD 2 SET REPORT_MS 1500` |
| `NCU1 car01 idC POLL 2 OK CONFIG report_ms=1500` | `NCU1 car01 idC IDLE` |

表中第二条命令需要 manage 或 bench。无待发命令时对端应答 IDLE。建议先持久化本次结果，再下发下一序号。对端需要以设备号和命令序号去重。命令编号与上报序号相互独立。

- 登录成功、清醒、无待确认上报时，最多每秒轮询一次，最多一个轮询在途。补传、登录和心跳优先。休眠期间不轮询，不保证下行时延。
- 只接收同会话、本次请求 ID 和上次已处理序号加一的十进制编号。序号从 1 开始。命令正文为 1 至 80 个大写 ASCII 字母、数字、下划线或单空格。拒绝前后空格、连续空格和控制字节。到达事件循环时距离投递满 3000 ms 的回复作废。普通 LOGIN、UPLOAD、HEARTBEAT 仍要求原有精确回执。
- 格式错误、重复、跳号或过期不推进序号。已进入命令表的请求即使返回 DENIED、INVALID 或 FAILED 也消耗该编号。后续轮询重复携带最近结果，直到处理下一条命令。在正确通道重新登录后读取最近结果即可恢复对端进度。
- `COMMANDS` 显示 policy、last、report_ms、virtual_find 和本次启动以来应用层的 denied。`COMM` 的 confirmed 包含有效轮询，rejected 包含不符合预期的应答。MQTT 会忽略不匹配的消息，直至收到匹配应答或本次等待超时。

## 命令表

| 命令 | 处理与反馈 |
|---|---|
| `GET VEHICLE` | 电源模式、车速、SOC、充电状态、供电毫伏、运动和 SOS。车速单位 0.01 km/h，缺失的速度、SOC、充电状态返回 -1。无需位置数据 |
| `GET DTC` | 当前及历史故障位图，不清除故障 |
| `GET TRIP` | 行程号、毫秒和累计米数 |
| `GET CONFIG` | 行驶周期上报间隔 report_ms |
| `SET REPORT_MS n` | 整数 1000 至 60000 ms，默认 10000 ms。影响下次点火后的首次及后续周期上报，不修改心跳和事件触发 |
| `GET OTA` | 状态 0 空闲、1 下载事务、2 试运行，以及确认和中止次数 |
| `OTA BEGIN` | 启动现有升级状态机，不下载文件 |
| `OTA READY` | 对本机预置镜像进行签名验证。缺少文件或验签失败时中止。试运行确认保留在本地 |
| `OTA CANCEL` | 中止当前事务。取消不要求车辆驻车 |
| `CONTROL FIND` | 仅 bench 设置 5 秒模拟状态，失去允许条件时提前结束，不发送 CAN 或操作硬件 |

配置修改、升级开始和就绪、模拟寻车要求驻车、供电正常、无 SOS、无运动或撞击标志且无已知非零车速。manage 或接入总线时升级要求有效零车速。已观测车速或其来源失效后，必须重新取得有效零值。仅无总线且尚未观测车速的独立台架允许省略该样本。常驻服务把验签交给后台，接收结果与试运行确认时重新核对条件。未开放远程确认升级、任意路径、原始 CAN、诊断写入或执行器控制。未实现真实分区刷写。

## 分层与存储

[通信线程](../../Project/Platform/Linux/communication/client.cpp)校验会话和消息格式，通过有界队列交给事件循环。[应用服务](../../Project/Application/command_service/command_service.cpp)统一解释命令和判断权限。[RTE](../../Project/RTE/commands.cpp)读取业务状态或调用原有 OTA 服务。传输实现不接触车辆执行逻辑。

[NvM](../../Project/BSW/Storage/nvm.cpp)在旧格式前附加可选的 CMD1 进度，保存最近序号、周期和结果。与上报队列一同加密并提交后才发出下一次轮询。旧快照按序号 0 和默认周期加载。首次处理命令后，旧版程序无法识别新快照，降版前必须规划存储迁移。掉电、队列文件被回滚或配置不同的存储路径可能影响去重。这里不承诺物理动作恰好执行一次。

[协议测试端](../../tests/integration/session_contract.py)提供轮询应答示例。[业务测试](../../tests/integration/test_commands.py)覆盖权限、序号、参数保存、模拟寻车与签名门控。另有 [MQTTS 测试](../../tests/integration/test_cloud.py)和 [BLE 跨通道测试](../../tests/integration/test_bluez.py)。
