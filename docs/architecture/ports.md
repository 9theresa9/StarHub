# StarHub 的通用端口与装配

同类设备共用一条业务链路。选择哪块 CAN 控制器、用哪个服务号、怎样连接外部设备，由车型配置和启动代码决定。帧转发、会话回执、单次采样和持久确认各自有不同的完成条件，因此分别使用类型明确的端口。

| 能力 | 稳定契约 | 在哪里替换 | 验证入口 |
|---|---|---|---|
| 报文收发 | [FramePort](../../Project/Platform/Linux/can/frame_port.hpp) 的 descriptor、capabilities、receive、send、counters | [FramePorts](../../Project/Platform/Linux/can/frame_port.cpp) 注册表及 System 传入的 FrameDrivers | [test_ports](../../tests/unit/test_ports.cpp) |
| 业务通信 | [Transport::exchange](../../Project/Platform/Linux/communication/transport.hpp) 收到同一个 Exchange，返回 accepted、rejected 或 failed | [传输工厂](../../Project/Platform/Linux/communication/drivers.cpp)和配置解析 | [test_transport](../../tests/unit/test_transport.cpp) |
| 会话地址 | [诊断绑定](../../Project/BSW/Communication/routes.hpp)及 [EthernetConfig](../../Project/Config/network.hpp) | 路由文件、网络启动参数 | [test_relay](../../tests/unit/test_relay.cpp)、[test_vcan](../../tests/integration/test_vcan.py)、[test_ethernet](../../tests/integration/test_ethernet.py) |
| 外设采样 | [DeviceInput::Driver](../../Project/Platform/Linux/device/input.hpp) 把控制器编号和选择器转换为一次读取 | 采样进程调用 parse 时可传入附加驱动 | [test_device](../../tests/unit/test_device.cpp) |
| 持久化 | [CheckpointPort](../../Project/BSW/Storage/checkpoint_port.hpp) 产生一致快照并持久化 | [EcuM](../../Project/System/ecum.cpp) 负责恢复、选择后端及提供密钥冲突检查 | [test_writer](../../tests/unit/test_writer.cpp) |

## 一条报文如何经过不同设备

```mermaid
flowchart LR
  C[SocketCAN] --> F[FramePorts]
  U[UDP 和 SOME/IP 通知] --> F
  X[自定义帧驱动] --> F
  F -->|绑定来源和观察时间| G[GatewayPath]
  G -->|授权和重映射| R[PduR]
  G -->|独立信号采集| M[Com 或 Database]
  R --> I[CanIf]
  I -->|目标副本| O[FramePorts 出口检查]
  O --> D[目标驱动 send]
```

驱动需要独占可由 epoll 监听的非阻塞描述符。每次 receive 最多返回一个帧、控制器事件或 PortResult。send 返回同一组结果码，完整提交时为 ok。接收硬错误会触发[单端口退避](../verification/port-recovery.md)。来源总线始终取自装配表。出口统一检查被动模式、帧格式、长度及保留诊断地址。驱动接受发送请求只说明本地投递成功。总线仲裁成功和对端收到数据还需要单独的证据。

### 添加一个测试端口

完整可运行的 [Unix 数据报示例](../interfaces/gateway-extensions.md#自定义帧端口与白名单)展示如何实现 FramePort、注册工厂并使用 DBC 命名白名单。下面的片段说明单元测试如何替换同一端口。

使用 [内存驱动测试](../../tests/unit/test_ports.cpp) 中的 open_memory。该驱动以 eventfd 模拟可读事件。把工厂表传给最小入口 serve_gateway 的第二个参数，或产品入口 serve 的末参数。

```cpp
const cp::host::FrameDriver drivers[] = {{"memory", open_memory}};
return cp::host::serve_gateway(gateway, drivers);
```

```text
PORT C memory input RX
PORT D memory output
ROUTE C 321 1 BODY D TO=322
```

测试故意上报来自 H 的帧，预期只使用实际绑定的 C。目标 D 收到 322。队列占满时下一次发送应失败。向只读口 C 发送必须失败。驱动只在初始化时注册，配置不能指定动态库路径，也不能覆盖内置驱动。没有注册 memory 的在线程序会拒绝这份配置。离线回放不打开端口，可直接检验逻辑路由。

当前帧契约以标准 CAN 与 FD 为载荷模型。端口最多八个、规则最多 256 条。新增能承载该模型的设备无需修改 PduR。若要承载原生以太网服务、不同寻址模型或超长载荷，应单独定义相应类型，避免把任意字节强塞进 CAN 帧。

## 改车型时只改配置

```text
VERSION 2
BUS H vcan2 FD
UDP C 35001 35002 SOMEIP 5202 8102
ISOTP H 710 718
DIAG H 1001 700 708 35003 0E10
ROUTE H 321 4 DRIVE C
```

路由文件中的 ID 与逻辑地址使用十六进制，端口使用十进制。JSON 清单和环境变量的数字使用十进制。

| 参数 | 作用和默认行为 |
|---|---|
| ISOTP | 本地 Dcm 的通道、请求 ID 和响应 ID。默认 A、7E0、7E8。仍需开启 NCU_ISOTP=1 |
| TARGET | 复用已声明的 DIAG 端口、总线和测试仪，只增加逻辑地址与独占 CAN ID 映射 |
| DIAG | 只读诊断桥的目标地址、请求和响应 ID、回环 TCP 端口、可选测试仪地址。末项默认 0E00 |
| UDP 的 SOMEIP 后缀 | 可选服务号和事件号，缺省 5101 和 8001。两个字段必须一起提供 |
| NCU_DOIP_TESTER、NCU_DOIP_ENTITY | 本地 DoIP 服务使用的测试仪与网关地址，默认十进制 3584 和 4096。需要 NCU_DOIP_PORT |
| NCU_SOMEIP_SERVICE | TCP 快照服务和 SD 共用一个服务号，默认十进制 20736。需要 NCU_SOMEIP_PORT。E2E 和认证数据 ID 仍遵循原协议 |

[生成器](../../tools/gateway_config.py)支持通道字段 driver、notification，顶层 isotp 数组和 diagnostics 列表内每条映射的第六项。示例中的通知参数在 JSON 中写作 `"notification": [20994, 33026]`。接线、诊断地址或服务标识改变后需要重启，热更新只接受接线不变且版本更高的规则。

## 更换业务通信与存储

[SessionPort](../../Project/RTE/session_port.hpp) 只暴露会话就绪、请求移交、命令轮询和确认所需的类型。SessionClient 无需包含 Runtime 定义。断链时释放传输实例，清除暂存请求，提高连接代号，按 1 至 30 秒退避重登。旧代号的结果无法确认新队头。请求与回执各有四个槽，结果溢出会触发重新登录。`COMM` 的 request_rejected、result_lost、epoch 和 retry_at 可用于观察恢复过程。

HTTPS、MQTTS 和 BLE 使用统一的会话请求、定位裁剪、回执及重传逻辑。默认三种驱动由 NCU_TRANSPORT 选择。新驱动可在装配阶段提供自己的 TransportDriver 创建函数。实际接入仍需校验该传输的地址、凭据和权限。不要把测试驱动注册为可由外部环境直接启用的生产通道。

回放模式用 CheckpointPort 逐条同步发布。在线模式由 CheckpointWriter 异步发布。换后端须保留快照一致性、持久确认、恢复和密钥隔离语义。采样程序单独运行，阻塞的设备读取不会在网关事件线程执行。

这些端口的自动化用例已随 `d3bd4b0` 通过 [Linux NCU 合成验证](../verification/review.md)。设备替身、回环和虚拟网络仍不能证明实车或物理外设兼容性。
