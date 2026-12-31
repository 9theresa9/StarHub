# StarHub 工程分层与模块归属

StarHub 采用手写 C++20 的 AUTOSAR Classic 风格分层。根目录 [main.cpp](../../main.cpp) 调用 `cp::system::run()`。最小网关、外设采样和完整产品分别链接 [core.cpp](../../Project/System/core.cpp)、[sample.cpp](../../Project/System/sample.cpp) 和 [ecum.cpp](../../Project/System/ecum.cpp)。应用服务位于 `Project/Application/*_service`，拥有同名头文件与实现。原嵌入式固件及其工具链不参与构建。

## 从目录定位功能

```text
StarHub/
├── main.cpp
├── CMakeLists.txt                  可执行程序、编译选项、CTest
├── Project/
│   ├── CMakeLists.txt              核心、Linux 和可选产品目标
│   ├── Application/                 应用软件 ASW
│   │   ├── command_service/         下行命令解析、授权和台架模拟状态
│   │   ├── gateway_service/         帧处理结果、统计与转发故障
│   │   ├── vehicle_service/         车辆状态、行程、运动、定位与围栏
│   │   ├── peripheral_service/      外设观测、电量与有效期
│   │   ├── network_service/         蜂窝状态、弱网与重拨
│   │   ├── platform_service/        登录、心跳、确认与重试
│   │   ├── ecall_service/           SOS 锁存和事件
│   │   └── ota_service/             升级条件与事务状态
│   ├── RTE/                         类型、事件分发、调度与快照查询
│   ├── BSW/
│   │   ├── Communication/           CanIf、PduR、Com、DBC 矩阵、CanSM、SOME/IP、SD、E2E
│   │   ├── Diagnostics/             Dcm、Dem、DoIP
│   │   ├── Security/                KeyM、SecOC、Csm
│   │   ├── Storage/                 NvM
│   │   └── System/                  BswM、WdgM、故障变化日志
│   ├── Config/
│   │   ├── vehicle_profile/         通用车型矩阵与路由组
│   │   ├── diagnostics/             故障源与 DTC 映射
│   │   └── network.hpp、schedule.hpp 网络参数与调度预算
│   ├── Platform/Linux/              os、can、ipc、storage、device、gnss、bench、communication、cloud、ble、ethernet、modem、recorder
│   └── System/                      EcuM 启动与资源装配
├── config/                          回放、linuxptp、systemd 等台架配置
├── tests/                           architecture、unit、integration、fixtures
├── tools/                           Linux 台架工具
├── docs/                            architecture、interfaces、verification
└── .github/workflows/linux.yml      Linux NCU 构建和验证
```

## 网关调用链

以 `CAN A 123#0102` 为例。

1. [台架命令](../../Project/Platform/Linux/bench/commands.cpp)或 [SocketCAN](../../Project/Platform/Linux/can/socketcan.cpp) 构造帧。完整产品经 [Runtime::can](../../Project/RTE/events.cpp) 进入 GatewayPath，最小网关经 [standalone.cpp](../../Project/Platform/Linux/can/standalone.cpp) 直接进入 GatewayPath。
2. [CanIf](../../Project/BSW/Communication/canif.cpp) 校验帧并提供发送端口。[PduR](../../Project/BSW/Communication/pdur.cpp) 匹配源、ID、长度并检查分组和控制器状态。[GatewayPath](../../Project/RTE/gateway.cpp) 独立调用 Com 或 Database。
3. GatewayPath 将处理结果交给 [Gateway](../../Project/Application/gateway_service/gateway_service.cpp)。每次接收计入拒绝、未匹配、仅观测、长度错误、策略阻止、转发成功、转发失败之一。只有尝试发送的帧能更新 TX 故障。采集单独计数，发送失败仍能产生车辆观测。
4. [Vehicle](../../Project/Application/vehicle_service/vehicle_service.cpp) 收到速度 513，按 0.01 km/h 计。遥测事件进入 [NvM](../../Project/BSW/Storage/nvm.cpp) 队列。[Platform](../../Project/Application/platform_service/platform_service.cpp) 按会话状态推进发送，平台重试不会再次转发 CAN 帧。

运行 `SELFTEST` 核对[帧数守恒与独立采集计数](../interfaces/routing.md)。

## 修改入口与依赖约束

| 变更需求 | 修改位置 | 边界 |
|---|---|---|
| 新增业务服务 | Application 下新增同名的 `xxx_service/xxx_service.hpp` 和 `.cpp` | 服务只引用自己的头文件和 [RTE 端口](../../Project/RTE/ports.hpp)，跨服务调用由 RTE 装配 |
| 新增信号或更换矩阵 | Config/vehicle_profile 和 BSW/Communication | 配置使用通信类型。业务组件接收解码后的物理量 |
| 调整运行顺序或时限 | [RTE 调度](../../Project/RTE/runtime.cpp)及对应服务 | 一个调度线程写入运行状态。Linux 事件循环提供单调时钟 |
| 新增故障 | [事件配置](../../Project/Config/diagnostics/events.cpp)、BSW/Diagnostics/events.hpp 和 RTE/ports.hpp | 每个事件使用唯一位和三字节 DTC，变更已有标识前评估存量快照兼容性 |
| 新增传输方式 | [通信层接口](../../Project/Platform/Linux/communication/transport.hpp)与 Linux 适配器 | 复用 [SessionClient](../../Project/Platform/Linux/communication/client.cpp) 和业务会话，适配器不得修改队列或登录状态 |
| 新增诊断查询 | [Dcm](../../Project/BSW/Diagnostics/dcm.cpp)和 [RTE 查询](../../Project/RTE/queries.cpp) | 故障状态由 [Dem](../../Project/BSW/Diagnostics/dem.cpp) 管理 |
| 替换 Linux 设备或持久化实现 | Platform/Linux 对应子目录 | Linux 头文件和系统调用集中在平台层。BSW 定义记录与保护逻辑 |
| 更换启动后端 | [System/ecum.cpp](../../Project/System/ecum.cpp) | 启动选择和资源生命周期由 System 管理，运行模式仲裁由 BSW/System 管理 |

## 构建边界

[顶层 CMake](../../CMakeLists.txt) 只启用 CXX。项目内部直接调用 C++ 接口。Linux 系统调用、libsystemd、libsodium、OpenSSL、libcurl 和 libmosquitto 保留其原生 ABI。安装了 sodium.h 时直接包含该头文件，仅有 libsodium.so.23 时由 Csm 内部声明所需外部函数。

[分层构建清单](../../Project/CMakeLists.txt) 将网关、Linux CAN、诊断、安全、以太网、持久化和具体产品分开。新增实现文件需登记到唯一的目标。详见[构建组合](gateway-template.md#构建组合)。

服务器本地可配置 CMake、编译、检查和测试，正式 CI 验收由 [Linux NCU](../../.github/workflows/linux.yml) 执行。按[通用端口](ports.md)选择 FramePort、Transport、DeviceInput::Driver 或 CheckpointPort，核对调用方、资源归属和完成条件。本地按 [AGENTS.md](../../AGENTS.md) 运行分层和规范脚本。测试样例放在 [tests/fixtures](../../tests/fixtures)，[验证记录](../verification/review.md)按提交列出结果。
