# Linux 中央网关模板

从[基线审查和分阶段方案](gateway-review.md)开始，按[实验路线](../verification/gateway-lab.md)阅读代码。本文描述验证分支 `d3bd4b0`。三个程序均已由 Linux NCU 构建，见[合成台架结果](../verification/review.md)。旧包 `f100865` 仅用于历史对照。

## 重构前

```mermaid
flowchart LR
  A[vcan0 或台架 A] --> R[Runtime]
  R --> P[PduR]
  P -->|合成表| B[vcan1]
  P -->|导入信号表后提前返回| D[Database]
  D --> R
  R --- Apps[车辆 / 诊断 / OTA / 会话 / 故障 / 调度]
  E[epoll] --> R
  E --> C[同步加密 / fsync / rename]
  C --> Q[控制回复与通信投递]
```

旧程序将合成路由和导入矩阵作为互斥路径。两个控制器共用全局转发开关。文件系统同步期间，同一线程无法继续读取套接字。原有通信、日志、记录仪已有独立线程，本次保留其队列和生命周期。

## 当前设计

```mermaid
flowchart TD
  M[main.cpp] --> S{System 装配}
  S -->|core.cpp| L[最小回放或 vcan]
  S -->|ecum.cpp| E[产品事件循环]
  F[Config / NCU_ROUTES / NCU_SIGNALS] --> G
  L --> G[GatewayPath]
  E --> R[Runtime 产品连接与调度]
  R --> G
  G --> P[PduR / CanSM / CanIf]
  P -->|逐出口非阻塞发送| LNX[FramePorts 或台架回调]
  G --> D[Database 或 Com]
  G --> A[Gateway 计数]
  D -->|Sample| R
  R --> V[车辆及其他独立 SWC]
  V -->|Outputs| R
  R --> H[FaultManager / Dem / WdgM]
  R --> T[SessionManager]
  T -->|SessionPort / SessionRequest| X[SessionClient / Transport]
  R --> U[UpdateFlow / Upgrade]
  U -->|异步验签| MNT[Maintenance]
  E -->|定时发布| Mon[只读计数页]
  LNX -->|离线| Reopen[设备重建线程]
  Reopen -->|候选端口| LNX
  R --> N[NvM]
  N -->|一致快照| W[CheckpointWriter]
  W -->|持久代号| Q[Replies 和 SessionClient]
  E --> I[EthernetServer]
  I -->|EthernetPort 只读| R
  I --> Z[SOME/IP / SD / DoIP / Dcm]
```

箭头表示调用或数据流。实际头文件依赖由 [边界检查](../../tests/architecture/check_layers.py) 约束。ASW 只能引用本组件和 `RTE/ports.hpp`，BSW 只引用 BSW 与端口类型，二者均不可包含 Linux 头文件。RTE 组合组件，Linux 只对接类型化接口、协议和配置，System 负责选择具体对象与寿命。平台不获得可写的车辆、会话或故障对象。

这是手写的 Classic Platform 风格框架。没有生成式 RTE、标准 BSW 配置工具链、MCAL 或 AUTOSAR OS。内核提供 CAN、ISO-TP、网络、时钟、线程和设备驱动。当前的 CanIf 是帧契约和发送回调。EthernetPort 提供只读车辆视图和诊断操作，Linux 的 bind_endpoint 与 Endpoint 负责网卡、TCP 和分包，未实现标准 EthIf API。[车型生成器](../interfaces/gateway-extensions.md)可读取 ARXML 的 CAN 帧定义子集，核心不依赖生成器。

## 模块职责和替换点

|层与源码入口|输入与 runnable|输出、所有者与验证入口|
|---|---|---|
|[Config](../../Project/Config/vehicle_profile/default_routes.cpp)|默认接口和许可、generic.cpp 的信号、diagnostics/events.cpp 的事件号、schedule.hpp 的节拍|启动期只读。车型矩阵来自 DBC 导入工具，外部路由见[路由契约](../interfaces/routing.md)。network.hpp 的网络字段由 Settings 读取和校验，轮询和服务内部超时仍有编译期常量|
|[CanIf 与 PduR](../../Project/BSW/Communication/pdur.cpp)|帧、功能组、电源和可用出口|只做许可与投递，不读信号库。替换 CanIf::Sender 可使用内存收集器或 Linux 发送。test_gateway|
|[Com 与 Database](../../Project/BSW/Communication/database.cpp)|同一源帧和单调时间|Collection 和信号质量，不控制发送。test_signals、test_routes.py|
|[Gateway SWC](../../Project/Application/gateway_service/gateway_service.cpp)|observe 接收不可变 RouteResult|帧级统计和逐出口故障，由 GatewayPath 持有。test_gateway|
|[网关 RTE](../../Project/RTE/gateway.cpp)|receive、signal、advance|拥有独立 CanSM、PduR、矩阵、统计。最小入口无需构造 Runtime。test_core.py|
|[产品 RTE](../../Project/RTE/runtime.cpp)|Scheduler 校验时间，Runtime::dispatch 调用各 runnable，events.cpp 分发应用事件|同线程调用，Outputs 提交 Event 或 Fault。test_scheduler、test_replay.py|
|[车辆组件](../../Project/Application/vehicle_service/vehicle_service.hpp)|receive、locate、motion、run、event_record|拥有信号有效期、行程和围栏。电源管理 BswM 只通过 RTE 提供 Mode。test_product.py|
|[其他应用](../../Project/Application)|Emergency、Upgrade、Network、PeripheralService、CommandService 接受状态或类型化请求|各自持有状态。条件、外设观测和时间由 RTE 传递。test_commands.py、test_native.py、test_bluez.py|
|[通信会话](../../Project/RTE/session.cpp)|Telematics::run 计算登录、重试、心跳，ack 匹配队头|SessionRequest 经 SessionClient 交给同一个 Transport::exchange 接口。HTTPS、MQTTS 和 GATT 共享授权和回执。test_session、test_cloud.py|
|[诊断和监控](../../Project/RTE/faults.cpp)|report、check、clear|Dem、Journal、WdgM 只在此处写。Dcm 分别属于本地、逻辑 A 和每个 DoIP 连接。test_native.py、test_protocols|
|[以太网](../../Project/Platform/Linux/ethernet/server.cpp)|TCP 就绪、SD 查询、EthernetPort|每端口单连接、512 字节收包、4096 字节应答、5 秒超时。SOME/IP 绑定可选 VLAN，DoIP 仍为回环。test_ethernet.py、test-ethernet.sh|
|[安全](../../Project/BSW/Security)|Csm 的存档与签名操作、KeyM 换钥、SecOC 台架认证|使用现有库，密钥对象独占，拒绝存储密钥复用。协议为教学子集。test_commands.py、test_ethernet.py|
|[存储](../../Project/BSW/Storage/checkpoint_port.hpp)|NvM 负责内存状态与编码，CheckpointPort 提供 capture 和 persist|Storage 提供文件实现，test_writer 用受控假后端。替换恢复介质还需在 System 接入恢复、锁和密钥检查|
|[Linux](../../Project/Platform/Linux/os/reactor.cpp)|epoll 就绪批次、单调时钟、终止信号|FramePorts、Control、Supervisor、Maintenance、CheckpointWriter 分别持有相应资源。test_pressure.py、test_vcan.py|

## 启动和关闭

1. [main.cpp](../../main.cpp) 只调用 `cp::system::run()`。目标链接时选用 [core.cpp](../../Project/System/core.cpp) 或 [ecum.cpp](../../Project/System/ecum.cpp)。异常在进程边界转换为退出码 1。
2. 最小入口构造 GatewayPath，加载路由并按通道绑定信号表，进入固定行缓冲回放或虚拟 CAN 循环。它始终处于网关唤醒模式，没有点火、云或存储业务。恢复计时在下一帧前推进。
3. 完整入口读取 Settings，构造 NvM 和 Storage。先加锁、校验主文件和 pending，再构造 Runtime、恢复 Dem、选择路由基线并校验采集源与信号角色。全部成功才调用 finish_recovery。回放逐行提交，常驻模式进入 serve。
4. 先屏蔽终止信号，再创建线程。主线程持有 epoll、signalfd、timerfd 和平台对象。站点选择的服务创建工作线程，最后只对事件线程设置可选 CPU 亲和性及优先级，完成端口绑定、路由定时器创建及首次设定后，先通知 systemd，再输出 READY。
5. 每次就绪先检查单调时间，首次或毫秒变化时先处理到期任务。epoll 每批最多 8 个就绪项，单帧端口另有 [8 帧与 200 µs 的读取预算](../verification/gateway-scheduling.md)。未读数据由水平触发继续通知。运行任务后提交快照，按已落盘代号释放回复。
6. SIGTERM/SIGINT 启动[停机期限](../interfaces/supervision.md#常驻停机期限)，停止接收、发布 STOPPING、等待检查点并保存脏状态、结束记录、输出状态。RAII 按逆序关闭队列、等待线程、释放套接字和文件锁。未完成的维护命令没有成功确认，调用方重连后应查询状态。SIGHUP 在启用通信时触发异步换证。

## 报文与故障路径

- `recvmsg → FramePorts::receive → Runtime::can → GatewayPath::receive → PduR::receive → CanIf::send → FramePorts::send → write`。最小程序直接进入 GatewayPath。一次发送成功仅表示内核接受副本。
- `GatewayPath::deadline → RouteAlarm::arm → epoll_wait → GatewayPath::advance → PduR::advance → CanIf::send`。两个在线入口均以路由专用 timerfd 处理心跳和周期副本。发送回调统一维护出口成功、错误和恢复，只有输入帧进入帧级统计。
- `CONFIG RELOAD → Maintenance → RouteStore::commit → Control::complete → Runtime::reload_routes → PduR::install`。维护线程预先绑定周期槽、持久化候选，主线程在事件边界切表并交还旧表，由维护线程释放。参见[重启选表规则](../interfaces/gateway-extensions.md#重载与失效)。
- `GatewayPath::collect → Database::receive 或 Com::unpack → Collection → Vehicle::receive → Outputs::publish → NvM::push`。原始记录仪从独立 RAW 套接字获取帧，过滤与路由均不改变其采集范围。
- `CAN_ERR_BUSOFF → GatewayPath::signal → CanSM → FaultManager → Dem / Journal → FaultLog`。A 至 H 独立映射 DTC。掉线撤销相关周期副本、矩阵样本及其发布的车辆角色。重启必须由驱动确认并经过 100 ms 稳定期。
- `CAN_ISOTP → dispatch_isotp → Runtime::bus_diagnostic → Dcm`。内核负责分段与流控。`TCP → Endpoint::cycle → DoIP::request → Dcm` 独立维护激活和会话。SOME/IP 经认证与 P05 校验后读取快照，SD 在 UDP 上处理受限 FindService。
- `SessionManager::run → SessionClient::flush → Transport::exchange → SessionClient::update → Runtime::ack → NvM::pop`。命令回执和序号与队列同一检查点发布。OTA 验签在维护线程进行，交回事件线程后再次检查状态和远程授权。

## 构建组合

|工作流配置|目标与用途|
|---|---|
|`NCU_BUILD_TBOX=OFF`|`ncu_gateway_core` 加 `ncu_linux_io`、`ncu_linux_can` 和 `gateway_core`。仅使用 C++20 及 Linux 系统接口，开启测试时需要 Python|
|上述配置再加 `NCU_BUILD_ETHERNET=ON`|另建诊断、安全、以太网协议和 Linux 端点库，使用 libsodium。可独立运行 test_protocols。最小程序不自动开放网络端口|
|默认 `NCU_BUILD_TBOX=ON`|生成完整 `tbox`、最小网关 `gateway_core` 和独立采样 `gateway_sample`。产品集成所有原传输、记录和外设后端，按运行配置启用，默认需要全部产品开发库|
|`NCU_WITH_HTTPS=OFF`|去掉 HTTPS 源文件与 libcurl 查找和链接|
|`NCU_WITH_MQTTS=OFF`|去掉 MQTTS 源文件与 libmosquitto 查找和链接|
|`NCU_WITH_BLE=OFF`|去掉 BlueZ 电池采集及 GATT 传输。`NCU_BLE=virtual` 仍可回放外设输入|

三个传输选项默认开启，可组合关闭。精简产品仍保留统一会话、凭据处理、监督、调制解调器、以太网和记录仪，依赖 OpenSSL、libsystemd、libsodium、zlib 与线程库。选择 `NCU_BUILD_TBOX=OFF` 时不构建这些产品适配器。

服务器本地构建和 [Linux NCU](../../.github/workflows/linux.yml) 均可使用这些选项。完整产品没有为每个 SWC 分别设置裁剪开关。默认关闭的外设不会因为构建了适配器自动连接。独立以太网库仍需调用方装配只读端口和密钥来源。
