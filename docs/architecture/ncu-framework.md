# Linux 原生 T-Box 与网关架构

本程序采用 AUTOSAR Classic 的应用组件、RTE 和 BSW 职责划分。从启动入口到应用、RTE、BSW 和 Linux 适配层均使用 C++20。RTE、路由和服务均为本项目手工编写。未集成标准 AUTOSAR OS、供应商 MCAL、ARXML 生成器或认证工具链。

[项目分层和模块归属](project-layout.md)列出各层入口、文件命名与依赖规则。

## 完整产品的默认配置

多总线与最小入口详见[模板架构](gateway-template.md)。

```mermaid
flowchart TB
  subgraph ASW["应用组件"]
    G["Gateway · 转发结果与故障"]
    V["Vehicle · 车辆与行程"]
    E["Emergency · SOS"]
    U["Upgrade · 升级事务"]
    SENSOR["PeripheralService · 外设电量"]
    NET["Network · 蜂窝承载"]
    CMD["CommandService · 下行授权与校验"]
    T["Telematics · 会话与补传"]
  end
  R["RTE · 类型化端口与 runnable 调度"]
  R --> G & V & E & U & T & NET & SENSOR & CMD
  G & V & E & T -->|事件与故障| R
  subgraph BSW["基础软件"]
    C["CanIf"] --> P["PduR"] --> M["Com"]
    B["BswM · 电源与路由组"]
    D["Dem / Dcm · 故障与诊断"]
    N["NvM · 队列和故障历史"]
    K["Csm · 记录保护与验签"]
  end
  B -->|有效路由组| P
  M --> R
  R <--> B & D & N
  subgraph L["Linux"]
    O["EcuM · 资源初始化"]
    S["epoll / timerfd / signalfd"]
    I["Unix 域套接字或回放"]
    A["SocketCAN · vcan0"]
    Z["SocketCAN · vcan1"]
    F["文件系统"]
    TCP["TCP 端点 · DoIP 仅回环"]
    UDP["UDP · SOME/IP-SD"]
    RAW["SocketCAN · 所有可见接口"] --> REC["记录仪 · 队列与写盘"] --> F
    R -->|事件标记| REC
    BT["BlueZ · 授权外设"] --> R
    NM["ModemManager / NetworkManager"] <--> R
    H["SessionClient · 统一会话消息"] <--> X["Transport.exchange"]
    X <--> TLS["HTTPS / MQTTS"]
    X <--> GATT["BlueZ GATT"]
  end
  O --> S --> R
  I --> C
  I --> R
  A --> C
  A -->|ISO-TP| D
  TCP <-->|DoIP| D
  UDP -->|发布地址和端口| IP
  TCP <--> IP["SOME/IP · E2E / SecOC"] <--> R
  A -->|错误帧| SM[CanSM]
  Z -->|错误帧| SM
  SM --> R
  S --> W[WdgM]
  P --> Z
  N --> K --> F
  R <-->|类型化请求和回执| H
```

- [ASW](../../Project/Application) 持有业务状态。车辆组件只接收物理量，无法直接读写 CAN、访问文件系统或拨号。
- [RTE 端口](../../Project/RTE/ports.hpp) 定义信号、定位、加速度、运行条件、事件和故障。应用通过 `Outputs` 发布事件和报告故障。[Runtime](../../Project/RTE/runtime.cpp) 负责连接组件、构造事件快照、确定调度次序和调用服务。
- [通信 BSW](../../Project/BSW/Communication/com.hpp) 负责接收过滤、静态路由、信号解码。PduR 对每个获准出口各请求一次发送。关闭转发组或发送失败时仍可采集，逻辑休眠时停止转发和应用采集。独立[原始记录仪](../interfaces/recorder.md)仍可工作。上行 ACK 超时只影响遥测记录。
- [服务 BSW](../../Project/BSW) 分别管理工作模式、故障、诊断、队列和序号。[Csm](../../Project/BSW/Security/csm.cpp) 调用系统 libsodium。密钥路径和文件描述符只在 Linux 侧出现。
- [车载以太网](../interfaces/ethernet.md) 从 RTE 读取只读快照。KeyM 管理独立密钥，SecOC 持有连接挑战值，E2E 分别跟踪收发序号。DoIP 会话与本机、ISO-TP 分开，共享 Dem。
- [Linux 环境](../../Project/Platform/Linux/os/reactor.cpp) 持有时钟、信号、套接字和描述符。[启动入口](../../Project/System/ecum.cpp) 校验配置、恢复持久化数据、注入验签服务，最后选择运行后端。

`python3 tests/architecture/check_layers.py` 检查直接 include 依赖。ASW 与 BSW 之间只共享 RTE 端口类型。测试无法证明所有间接依赖和运行时行为符合 CP 规范。

## 启动和资源所有权

[main.cpp](../../main.cpp) 输出启动行，调用 `cp::system::run()`，将未处理的标准异常转换为退出码 1。[EcuM](../../Project/System/ecum.cpp) 依次构造以下对象，退出时按反向顺序销毁。

1. [Settings](../../Project/Platform/Linux/os/settings.cpp) 在启动时读取环境变量，持有后端枚举、套接字名、存储和升级文件路径。运行时只读这一份配置。回放模式只有在三个验签参数都未设置时才启用模拟验签。
2. NvM 持有本次运行的队列和诊断存档。[Storage](../../Project/Platform/Linux/storage/checkpoint.cpp) 持有文件锁并引用同一份 NvM。密钥直接读入不可复制的 Key 对象，构造后续资源发生异常时也会触发密钥析构清理。
3. Runtime 引用已完成加载的 NvM，恢复诊断记录并注入验签回调。Linux 回放或事件循环只负责触发提交，无需向存储层重新传入队列。RTE 持有单调时间，外部通过只读接口查询。

## 调度和生命周期

业务状态由单个事件循环写入。启用日志后，写盘线程只消费固定容量队列中的事件副本。详见[运行监控与恢复](../interfaces/supervision.md)。无 MCU 中断模拟、RTOS 任务、轮询延时或虚拟磁盘。以太网按有界批次收发，原始总线记录和蜂窝 D-Bus 操作分别由工作线程处理。定时器按单调时间计算实际经过时间，进程暂停后合并过期的周期事件，避免恢复时集中补发。

| 触发 | 调度行为 |
|---|---|
| 接收 CAN 帧 | CanIf 校验，PduR 按组转发，Com 按模式解码，RTE 将结果送给 Gateway，将允许采集的物理量送给 Vehicle |
| 接收点火、定位、电源、IMU | 参数校验后投递到对应端口，状态变化触发事件 |
| 50 ms 周期和每次就绪 | 复查信号年龄、行程、升级中止条件、电源模式、周期上报和登录重试 |
| 点火有效 | 新建行程，默认每 10 s 生成周期快照，间隔可通过[下行业务](../interfaces/commands.md)配置为 1 至 60 s，按有效车速区间计算行驶距离 |
| 驻车满 30 s | 在 ACC、SOS 和升级均未占用时进入逻辑休眠，在途上传最多延长 5 秒。详见[电源管理](../interfaces/power-cellular.md) |
| SOS | 独立锁存并唤醒。队列满仍保留当前进程的 SOS 状态 |
| SIGINT、SIGTERM | 通过 signalfd 退出，提交待保存状态，打印统计并释放资源 |

## 时序与数据一致性

车速单位为 0.01 km/h，时间积分只累计至最后有效时间。定位失效后清空围栏基线。离线队列最多保留 64 条记录，满时拒绝新记录并报告故障。每次只允许一条在途，等待 3 秒重试，重试三次后回到登录。心跳周期 15 秒。只在收到匹配的队头 ACK 后出队。断线保留记录，平台需按设备与序号去重。启用文件持久化后重启恢复队列、末序号和[故障历史](../interfaces/diagnostics.md)，当前故障由监测器重新判定。

本机控制端非阻塞发送，掉线只撤销模拟会话。常驻模式由后台线程完成文件同步及固件验签。检查点完成才释放依赖该代号的回复。快照编码、部分认证计算和队列同步仍在事件线程，见[时延边界与测量](../verification/gateway-lab.md)。

## 可替换项

车型信号保存在 [Project/Config/vehicle_profile/generic.cpp](../../Project/Config/vehicle_profile/generic.cpp)。平台会话只依赖链路、登录确认和 ACK，不绑定上市市场或监管协议。离线模式由台架控制端提供这些事件。启用[统一通信接口](../interfaces/communication.md)后，通信线程发送已持久化的上报副本，事件循环处理回执并推进队列。本机控制端失去登录和 ACK 注入权限。生产部署仍需对接车厂协议并验证鉴权和数据隐私。新增车控动作前必须具备车厂授权、车辆状态约束、诊断与反馈契约。[统一下行业务](../interfaces/commands.md)默认关闭，寻车仅修改台架模拟状态。
