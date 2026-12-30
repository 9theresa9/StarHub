# 国际厂商公开资料与 AUTOSAR Classic 对照

本轮选择 AUTOSAR CP R24-11 作为通信、模式管理与诊断的共同参考版本。ETAS 和 Vector 的公开资料用于核对组件职责。实现使用本项目的 Linux 事件循环、手写 RTE 和静态配置。这里记录的是可复测的局部行为，尚未进行 AUTOSAR 一致性认证或乘用车量产验收。

## 模块职责

| 公开依据 | 本项目落点 | 评审重点 |
|---|---|---|
| [ETAS RTA-BSW 模块清单](https://www.etas.com/en/products-services/vehicle-software-platform/autosar-classic-profile-rta-car/rta-car-details-integration/) 将 CanIf、PduR、Com 列入通信，将 Dcm、Dem 列入诊断 | [Communication](../../Project/BSW/Communication) 和 [Diagnostics](../../Project/BSW/Diagnostics) 分目录实现，应用经 RTE 上报结果 | 台架命令不直接改写故障记录，业务服务不操作 Linux 设备 |
| [Vector 对 Dem 的说明](https://elearning.vector.com/mod/glossary/showentry.php?eid=1737) 涵盖故障状态、环境数据和非易失存储 | [Dem](../../Project/BSW/Diagnostics/dem.cpp) 管理事件，[RTE](../../Project/RTE/runtime.cpp) 提供环境快照，[NvM](../../Project/BSW/Storage/nvm.cpp) 保存历史 | 只有启用文件持久化才能跨进程恢复。每个 DTC 持有最近一次故障的环境数据 |

## 行为与验证追溯

以下用例均在 [Linux 集成测试](../../tests/integration/test_native.py) 中。GitHub Actions 同时检查分层和字段配置。

| 参考条目 | 已实现的行为 | 代表用例 |
|---|---|---|
| [模式管理指南 §3.4.9](https://www.autosar.org/fileadmin/standards/R24-11/CP/AUTOSAR_CP_EXP_ModeManagementGuide.pdf#page=53) | [BswM](../../Project/BSW/System/bswm.cpp) 根据电源模式和组请求生成有效策略，[PduR](../../Project/BSW/Communication/pdur.cpp) 对匹配帧执行。手动关闭转发仍允许本地采集 | `test_route_groups`、`test_group_sleep_and_wake`、`test_blocked_route_preserves_tx_fault` |
| [Dem 的 SWS_Dem_00524、SWS_Dem_00625](https://www.autosar.org/fileadmin/standards/R24-11/CP/AUTOSAR_CP_SWS_DiagnosticEventManager.pdf#page=49) | 选用按 testFailed 上升沿计数的策略。首次置 1，同一故障持续期间保持，恢复后复发加 1，达到 255 后饱和 | `test_snapshot_edge_and_recovery`、`test_occurrence_saturates` |
| [Dcm 的 ReadDTCInformation](https://www.autosar.org/fileadmin/standards/R24-11/CP/AUTOSAR_CP_SWS_DiagnosticCommunicationManager.pdf#page=116) | [Dcm](../../Project/BSW/Diagnostics/dcm.cpp) 按可用状态位过滤数量和列表，读取记录标识、冻结帧、扩展数据及支持的 DTC | `test_read_dtc_filters`、`test_read_dtc_invalid`、`test_snapshot_edge_and_recovery` |
| 项目持久化策略 | 重启后恢复历史和冻结帧，清空当前状态等待监测器报告。校验失败时保留原文件并停止启动 | `test_encrypted_dtc_history`、`test_legacy_checkpoint_and_invalid_dtc` |

## 车型接入前的差距

- 路由分组、CAN ID、故障码和环境字段均为台架配置。接入具体车型前需要核对整车矩阵、网络唤醒关系及诊断数据库。当前只支持单向经典 CAN 转发，没有部分网络管理或完整 Com I-PDU 组管理。
- Dem 仅维护两个状态位。事件去抖、操作循环、故障确认、老化和替换策略仍需按车型定义。Dcm 可通过本地接口和虚拟 CAN 上的内核 ISO-TP 访问，默认和扩展会话均仅支持查询。[DoIP 台架](../interfaces/ethernet.md)已支持默认路由激活和独立的只读会话。诊断写入权限管理尚未接入。
- 休眠优先级、最近一次冻结帧、重启重评和本地 CLEAR 范围均为项目选择。文件持久化需要进一步验证断电恢复和写入时延。当前测试无法替代目标控制器上的负载测试、故障注入及 HIL。

详见[诊断接口与回放](../interfaces/diagnostics.md)、[车型矩阵](../interfaces/vehicle-profile.md)和[验证记录](../verification/review.md)。
