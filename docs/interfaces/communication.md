# T-Box 统一通信接口

一个进程维护一个业务会话和一条待确认队列。通过 `NCU_TRANSPORT` 在启动时选择通道。应用服务和 RTE 无需知道底层使用的协议。默认仅接收本次请求的业务回执。显式配置后，可通过独立 POLL 请求启用[统一下行业务](commands.md)。普通回执不能携带命令。

| 选择 | 传输和对端身份 | 需要蜂窝管理器就绪 |
|---|---|---|
| `https` | [HTTPS POST 与双向 TLS](cloud.md) | 配置了蜂窝管理器时需要 |
| `mqtts` | [MQTT QoS 1 与双向 TLS](cloud.md) | 配置了蜂窝管理器时需要 |
| `ble` | [BlueZ GATT 与独立通信密钥](ble.md) | 无需蜂窝网络 |

## 调用路径

```mermaid
flowchart LR
    A["Telematics · 登录、心跳、补传"] <--> R["RTE · SessionRequest"]
    R <--> N["NvM · 同一设备的加密队列"]
    R <--> C["SessionClient · 请求标识、位置策略、回执"]
    C <--> T["Transport.exchange"]
    T <--> H["HTTPS"]
    T <--> M["MQTTS"]
    T <--> B["BLE GATT"]
```

[Telematics](../../Project/Application/platform_service/platform_service.cpp)持有会话状态、在途序号和重试计时。[RTE](../../Project/RTE/runtime.hpp)提供 `take_request()`，登录、心跳、上报和轮询均使用 `SessionRequest`。[SessionClient](../../Project/Platform/Linux/communication/client.cpp)统一编码请求和预期应答，通过一个 [Transport::exchange](../../Project/Platform/Linux/communication/transport.hpp) 交换消息。传输实现只操作链路，调用 `Exchange::matches` 检查回执，返回 accepted、rejected 或 failed。只有事件循环可以推进业务会话及队列。

增加业务消息时统一修改消息类型、业务状态机、公共编解码及测试。增加通信方式时实现 Transport 和相应设备配置，不复制登录、ACK、队列和重试逻辑。外设电量是独立的传感器输入，`PERIPHERAL` 查询该值，`COMM` 查询统一通信状态。

## 部署和切换

- 所有通道均使用 `NCU_BACKEND=service`、`NCU_DEVICE_ID`、`NCU_OUTBOX` 和 `NCU_KEY_FILE`。设备号为 1 至 48 位 ASCII 字母、数字、下划线或短横线。`NCU_LOCATION` 默认 0，移除上报末尾的经纬度。1 允许对端收到精确坐标，包含积压记录。
- 通道、位置授权与状态查询分别使用 `NCU_TRANSPORT`、`NCU_LOCATION` 和 `COMM`。迁移旧配置时请查看[接口变更表](migration.md)。选用 BLE 时移除 IP 和 TLS 专属配置。禁止隐式降级或自动切换。
- 切换时正常停止进程，替换通道配置后重启。保持设备号、存储密钥和队列路径一致。加密快照保留历史 CLOUD1 设备绑定，登录后恢复未确认队头，重新生成请求 ID，重试计数从零开始。两端必须代表同一业务接收方，按设备号和序号进行持久化去重。不同信任域应分别配置队列和密钥，以免积压数据交付给其他接收方。
- 每次只激活一个通道。没有双通道同时出队、运行中热切换或手机端应用。GATT 端需要实现相同的回执契约。

## 消息与确认

每条消息均以单个 ASCII 空格分隔，不附加换行。下表中的 `id` 为每次请求用 OpenSSL 生成的 16 字节随机数，编码为 32 位小写十六进制。seq 和 retry 均为十进制。

| 请求 | 对应回执 |
|---|---|
| `NCU1 car01 id LOGIN` | `NCU1 car01 id LOGIN_OK` |
| `NCU1 car01 id HEARTBEAT` | `NCU1 car01 id PONG` |
| `NCU1 car01 id UPLOAD seq retry record` | `NCU1 car01 id ACK seq` |

可选 `POLL` 和 `CMD` 的格式、权限、错误反馈及持久化规则见[命令表](commands.md)。

## 运行与异常处理

[Runtime](../../Project/RTE/runtime.cpp) 产生类型化请求，事件线程先提交 NvM，再向[通信线程](../../Project/Platform/Linux/communication/client.cpp)交付副本。通信线程经有界队列返回结果，不能直接修改业务状态。断线后登录退避从 1 秒递增至 30 秒。业务 ACK 超时后按原有 3 秒周期重试，最多重试三次。休眠时撤销会话并忽略旧代回执，已发出的请求可能已在服务端生效。

用 `COMM` 查看协议、确认次数、拒绝次数和失败次数，用 `STATUS` 检查 session、depth、acked、timeouts。确认次数包括登录和心跳。三种通道均禁用 LINK、LOGIN_OK 和 ACK 台架命令，关闭控制端不会注销业务会话。其余传感器注入操作仅供受信同 UID 台架使用。部署时应使用专用低权限账号，隔离调试接口。

[公共测试](../../tests/integration/session_contract.py)用相同的 GNSS 输入验证位置策略、错误序号、过期回执、重试和去重出队。[跨通道测试](../../tests/integration/test_bluez.py)在 BLE 失联后切换到本地双向 TLS 服务，核对未确认序号和原始记录。
