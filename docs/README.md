# Linux NCU 评审索引

当前源码见 [main](https://github.com/9theresa9/StarHub/tree/main)。[历史验证记录](verification/review.md)对应提交 `d3bd4b0`。[Linux NCU 53018623080](https://github.com/9theresa9/StarHub/actions/runs/53018623080) 四项任务通过，主机与 ASan/UBSan 各 29/29。验证使用合成数据、回环和虚拟网络，尚未上实车。早期阶段的数字保留作历史对照。

先按[快速开始](../README.md#快速开始)下载并校验程序包。实验命令从仓库根目录执行，`$STARHUB_BIN` 指向解包目录。旧版 `dist/` 仅用于标明版本的历史对照。

从 [基线问题和分阶段方案](architecture/gateway-review.md)、[模块职责与调用链](architecture/gateway-template.md)、[CAN 路由配置](interfaces/routing.md) 和 [网关实验手册](verification/gateway-lab.md) 开始。以下材料补充完整产品接口与台架约定。

| 建议顺序 | 评审材料 | 关注点 |
|---|---|---|
| 接口清理 | [迁移表与优化清单](interfaces/migration.md) | 入口、配置、命令、矩阵格式与风险 |
| 本轮修改 | [调度和端口回归](verification/gateway-scheduling.md) | 失效、限频、批处理、换表及验证边界 |
| 网关回归 | [周期、采集与失效验证](verification/gateway-regression.md) | 调度、故障、配置恢复和升级互锁 |
| 四阶段改造 | [四阶段改造与验证边界](verification/four-stages.md) | 端口、Linux 故障、以太网、质量与旧版测量 |
| 故障实验 | [端口恢复与多 ECU 联调](verification/port-recovery.md) | 启动配置、退避、调度、审计及 systemd 示例 |
| 通用端口 | [装配方式与替换实验](architecture/ports.md) | 驱动、通信、诊断、存储、外设的契约和边界 |
| 动手扩展 | [自定义帧端口与白名单](interfaces/gateway-extensions.md#自定义帧端口与白名单) | 运行配套示例，核对端口、采集和转发边界 |
| 网关扩展 | [FD、SOME/IP、诊断桥、生成器与硬件](interfaces/gateway-extensions.md) | 配置、调用链、台架实验及未验证项 |
| 入口 | [目录分层与模块归属](architecture/project-layout.md) | 文件放在哪里，哪些层可以相互引用 |
| 1 | [总体架构](architecture/ncu-framework.md) | SWC、RTE、BSW 的所有权及 Linux 调度 |
| 2 | [功能覆盖](architecture/tbox-scope.md) | 各应用已实现的逻辑及剩余工作 |
| 3 | [车型信号](interfaces/vehicle-profile.md) | 合成矩阵、精度、超时与替换入口 |
| 4 | [接口和运行](interfaces/host.md) | 进程间通信、持久化、签名与输入格式 |
| 5 | [诊断与故障回放](interfaces/diagnostics.md) | 分组转发、DTC 状态、计数和冻结帧 |
| 6 | [厂商资料与 CP 对照](architecture/industry-alignment.md) | 公开依据、代码落点和测试追溯 |
| 7 | [运行监控与故障恢复](interfaces/supervision.md) | vcan、ISO-TP、看门狗、异步故障日志与中断恢复 |
| 8 | [统一通信接口](interfaces/communication.md) | HTTPS、MQTTS、BLE 共用会话、回执、补传及通道切换 |
| 9 | [车载以太网](interfaces/ethernet.md) | VLAN、SOME/IP-SD、E2E、SecOC、KeyM、DoIP 与 gPTP |
| 10 | [整车 CAN 原始记录](interfaces/recorder.md) | 事件预录、分段、压缩、导出、远程下载和丢帧核对 |
| 11 | [电源与蜂窝承载](interfaces/power-cellular.md) | ACC、保护、行程、虚拟模组、Linux 网络管理 |
| 12 | [BLE 适配](interfaces/ble.md) | GATT 对端协议、BlueZ、外设电量和模拟设备 |
| 13 | [下行业务](interfaces/commands.md) | 查询、上报参数、OTA、模拟寻车和命令进度恢复 |
| 14 | [验证记录](verification/review.md) | 实际验证、模拟范围、量产缺口 |

带读建议从 [main.cpp](../main.cpp) 和 [EcuM 入口](../Project/System/ecum.cpp) 开始，使用[样例](../tests/fixtures/tbox.in)跟踪一条 CAN 帧进入 [PduR](../Project/BSW/Communication/pdur.cpp)、[RTE 事件分发](../Project/RTE/events.cpp)、[Gateway](../Project/Application/gateway_service/gateway_service.cpp) 和 [Vehicle](../Project/Application/vehicle_service/vehicle_service.cpp)，再看 [Telematics](../Project/Application/platform_service/platform_service.cpp) 如何等待确认。
