# Linux NCU 网关与 T-Box 架构选型

2026-12-29 · 初期选型记录 · 仅限模拟数据和虚拟总线

> 此文保留编码前的候选对比及假设。当前实现以[总体架构](ncu-framework.md)和[验证记录](../verification/review.md)为准。

## 1. 建议与边界

第一阶段建议在 Linux 上自研最小 PDU 路由和采集逻辑，用 SocketCAN 接入，用文件回放复用同一个收帧入口。借鉴 [AUTOSAR Classic Platform](https://www.autosar.org/standards/classic-platform/) 的应用、RTE、BSW 职责划分。保留可迁移的 PDU 标识和接口边界，暂不生成 ARXML、RTE 或 AUTOSAR OS，也不声明 CP 合规。

选型时仓库中只有启动示例。下文均为设计和源码调研，没有集成第三方代码。若交付必须使用标准配置工具生成并集成 BSW、RTE，应先验证工具链和目标版本，再确定接口。

## 2. 同一条报文的路径

以 A 总线标准数据帧 0x123、长度 2、载荷 01 02 为例。第一阶段仅验证 Classical CAN。B 口保持 ID 和载荷。采集名单单独配置，例中允许采集这条报文。

```text
SocketCAN A / 文件回放
  → CanIf 接收映射 → RxPduId → PduR 静态路由
                                ├→ TxPduId → CanIf 发送映射 → SocketCAN B
                                └→ 本地采集入口 → 有界缓存 → 模拟上报
```

- **Linux 接入**持有套接字，按可读事件收帧，区分数据帧、远程帧、错误帧及标准和扩展格式。回放输入带逻辑通道名。文件和套接字使用同一映射规则。
- **CanIf 职责**按来源通道、帧格式和 CAN ID 映射接收 PDU，检查约定长度。接收无匹配、长度错误分别计数。发送映射由 TxPduId 给出目标通道和 CAN ID。PDU 标识独立于总线 ID。
- **PduR 职责**只查配置表，按接收 PDU 找到目标。没有路由就丢弃并计数。首版只配 A 到 B，排除重复目标。整帧转发无需经过应用层。参见 [R24-11 PDU Router 规范](https://www.autosar.org/fileadmin/standards/R24-11/CP/AUTOSAR_CP_SWS_PDURouter.pdf)。
- **T-Box 应用**通过项目内的本地接收接口获取允许采集的记录。该接口是原型扩展。若将来消费信号，按 COM 解包、RTE 端口、应用 SWC 的顺序设计。当前不增加空转发层。
- **所有权与隔离**先尝试非阻塞发送，再向采集端投递。同步路径借用收帧数据，异步采集时复制到 T-Box 自有缓存。发送失败独立计数。缓存满时建议丢新记录并计数，转发路径不等待重连、磁盘或网络。每个模块将资源和计数集中到自己的 context。

## 3. GitHub 方案比较

版本取调研时上游提交及提交日期。日期仅供判断近期活动。替换成本为设计估计。

| 候选及版本 | 对 A 到 B 的支持和缺口 | Linux 条件与替换成本 |
|---|---|---|
| [autoas/as](https://github.com/autoas/as/tree/3bc6b64dcc8a415b08e90d7ae0dfcfd3f36b8339) · 2026-12-28 | AUTOSAR 4.4 BSW 候选，有 CanIf、PduR、COM 和配置生成器。双 CAN 接口直转待验证，需补采集与断连处理 | Python、SCons。上游[搭建示例](https://github.com/autoas/as/blob/3bc6b64dcc8a415b08e90d7ae0dfcfd3f36b8339/doc/CN/build-env-setup.md)以 Windows 为例，Linux 双通道适配待测。生成配置耦合较高 |
| [openAUTOSAR/classic-platform](https://github.com/openAUTOSAR/classic-platform/tree/09433770bebb8f27a7b480d7c96d814c68ffed3e) · 2020-04-02 | Arctic Core 平台分支，具备接口网关发送逻辑。可参考路由实现，仍需配置双通道并补采集 | 有 [GNU/Linux 用户态目标](https://github.com/openAUTOSAR/classic-platform/tree/09433770bebb8f27a7b480d7c96d814c68ffed3e/boards/gnulinux)，需核对 make、编译器与驱动。上游更新间隔长，整栈替换成本高 |
| [linux-can/can-utils](https://github.com/linux-can/can-utils/tree/29a478bf414dc04a4b1ef6ef932cd27be7684f66) · 2026-12-27 | 独立工具。cansend 注入、candump 观测、cangw 可作独立基线。缺少 CP 路由配置和 T-Box | 依赖 [SocketCAN](https://docs.kernel.org/networking/can.html)、vcan 和 iproute2。仅用作外部测试工具，替换成本低 |

### 源码依据与取舍

autoas/as 的 [PduR_RxIndication](https://github.com/autoas/as/blob/3bc6b64dcc8a415b08e90d7ae0dfcfd3f36b8339/infras/communication/PduR/PduR.c#L80-L99) 调用目标 RxIndication。[生成器](https://github.com/autoas/as/blob/3bc6b64dcc8a415b08e90d7ae0dfcfd3f36b8339/tools/generator/PduR.py#L198-L208) 的 CanIf 表仅填写 CanIf_Transmit。若要复用，先生成一条 CanIf 到 CanIf 的 IF 路由并跟踪实际回调。已有 TP 诊断转发示例不能证明这条路径可用。

Arctic Core 的 [直接转发](https://github.com/openAUTOSAR/classic-platform/blob/09433770bebb8f27a7b480d7c96d814c68ffed3e/communication/PduR/src/PduR_Logic.c#L228-L239) 调用 RouteTransmit，后者有 [CanIf_Transmit 分支](https://github.com/openAUTOSAR/classic-platform/blob/09433770bebb8f27a7b480d7c96d814c68ffed3e/communication/PduR/src/PduR_Routing.c#L78-L96)。建议先读这两个函数，再看生成配置。尚未确认完整主机构建和运行。

### 许可和资源

- [AS 许可](https://github.com/autoas/as/blob/3bc6b64dcc8a415b08e90d7ae0dfcfd3f36b8339/LICENSE)提供 GPLv3 和商业许可选项。Arctic Core 分支标注 GPLv2，具体文件另核。若按 GPL 分发受其覆盖的二进制，应保留许可和版权声明并按对应版本提供相应源码。参阅 [GPLv2](https://choosealicense.com/licenses/gpl-2.0/) 和 [GPLv3](https://choosealicense.com/licenses/gpl-3.0/)。项目许可尚未选定。
- 本次核对的 cansend.c、candump.c、cangw.c 标注 GPL-2.0-only 或 BSD-3-Clause。若选择 BSD 路径再分发，保留版权、条件及免责声明，不用作者名背书。其他文件逐项核查。
- 各方案 CPU、峰值 RSS、转发延迟和丢帧数均未实测。后续用相同输入、帧率、时长和日志等级比较，单列外部工具开销。T-Box 缓存数据区按容量乘记录结构体大小计算，另记队列元数据。容量待定。

## 4. 原型验收计划

本机检查发现 ip 可用，未发现 vcan 接口，PATH 中未找到 cansend、candump。以下命令待执行。仅在隔离测试机上使用新建的虚拟接口，需 vcan 支持及网络管理权限。测试应用期间禁用同路径的内核转发，防止重复转发。

```sh
ip link add dev vcan0 type vcan
ip link add dev vcan1 type vcan
ip link set vcan0 up
ip link set vcan1 up
candump -L vcan1
```

启动后续原型，映射 A 为 vcan0、B 为 vcan1。保持监听，在另一终端逐项注入。每项记录前后计数差值及 B 口报文。

| 输入与条件 | 期望 | 实际 |
|---|---|---|
| `cansend vcan0 123#0102` | B 恰好一帧 123#0102，采集一条 | 待执行 |
| `cansend vcan0 124#0102` | B 无帧，采集不增加，未匹配计数加一 | 待执行 |
| 暂停上报消费，清空容量为 N 的缓存，连续注入 N+1 条允许帧 | B 收到 N+1 帧，缓存保留 N 条，溢出加一 | 待执行 |

无虚拟接口时可用相同输入做文件回放，将发送结果记录到内存。回放只验证映射、路由、缓存和计数，SocketCAN 实际收发仍需独立验收。
