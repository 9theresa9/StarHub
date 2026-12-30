# Linux NCU 评审索引

本版交付一个 Linux 原生程序。嵌入式工程仅提供业务需求线索。仓库内不包含固件源码、启动任务、MCU 兼容层和原工程的测试桩。回放与常驻服务使用同一个 RTE 和同一套应用组件。

| 建议顺序 | 评审材料 | 关注点 |
|---|---|---|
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
