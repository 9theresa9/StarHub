# StarHub 接口迁移与优化清单

从 `f100865` 迁移到验证分支 `d3bd4b0` 时，按[快速开始](../../README.md#快速开始)在独立目录解包，不覆盖基线或复用旧的可执行文件链接。

## 逐项迁移

| 已移除的入口 | 当前入口 | 迁移注意事项 |
|---|---|---|
| `gateway` 可执行文件链接 | `tbox` | 修改启动脚本。`gateway_core` 用于最小网关，`gateway_sample` 用于单次外设采样 |
| `NCU_CLOUD` | `NCU_TRANSPORT` | 取值 `https`、`mqtts` 或 `ble`。IP 端点继续使用 `NCU_CLOUD_HOST` 和 `NCU_CLOUD_PORT` |
| `NCU_CLOUD_LOCATION` | `NCU_LOCATION` | 保留原来的 0 或 1，默认 0。旧变量即使留空也会使产品拒绝启动，需从环境与 profile 移除 |
| `CLOUD` | `COMM` | 解析响应的客户端需要同步替换行首。证书查询仍使用 `CERT` |
| `BLE`、`BLE UP`、`BLE DOWN`、`BLE SAMPLE 50` | `PERIPHERAL` 及相同参数 | 只改台架命令与响应前缀。`NCU_BLE` 继续配置外设采集，BLE GATT 业务传输独立选择 |
| `DID F189` | `UDS 22F189` | 改读十六进制肯定响应 `UDS 62F1894E43552D484F53542D302E31`。该值为合成台架标识 |
| JSON 的 `diagnostic` 单数组 | `diagnostics` 二维数组 | 单个 ECU 也使用列表，例如 `"diagnostics": [["A",4097,1792,1800,35003]]`。路由文件仍写 DIAG |
| `NCU1` 信号矩阵 | `NCU2` 信号矩阵 | 用原始 DBC 和角色映射重新导出。每一行增加经典 CAN 或 FD 标记，单改文件头会失败 |

`NCU1` 同时用于通信协议和加密存档标识，这两处继续沿用。保留存储恢复、设备绑定和待确认序号，不应替换现有队列文件。退役命令在回放模式返回退出码 2，在常驻控制口返回 `REJECTED`。

C++ 扩展也需要重新构建。外设驱动注册只填写名称、选择器范围和读取函数，`DeviceInput` 隐藏控制器与选择器，移除 Kind 枚举。通信是否需要网络由 `TransportDriver::network` 决定。记录仪台架写入改为私有回调。`PduR::receive` 须传递单调毫秒。帧内不再复制无人读取的 Linux 时间戳，最近接收时间仍可从 `METRICS observed_tai_ns` 查看。

## 离线验证

在仓库根目录执行。DBC 转换使用 cantools 40.2.1。以下命令只向临时目录写入生成结果。

```sh
set -eu
out=$(mktemp -d)
python3 -B tools/import_dbc.py tests/fixtures/passenger.dbc "$out/passenger.signals" --map tests/fixtures/passenger.json
python3 -B tools/import_dbc.py tests/fixtures/fd.dbc "$out/fd.signals"
python3 -B tools/gateway_config.py tests/fixtures/gateway.json "$out/gateway.routes" --catalog tests/fixtures/motion.arxml
diff -u tests/fixtures/passenger.signals "$out/passenger.signals"
diff -u tests/fixtures/fd.signals "$out/fd.signals"
diff -u tests/fixtures/gateway.routes "$out/gateway.routes"
python3 -B tests/unit/test_generator.py
```

运行时回归见 [test_native](../../tests/integration/test_native.py)、[test_product](../../tests/integration/test_product.py)、[test_cloud](../../tests/integration/test_cloud.py) 和 [test_bluez](../../tests/integration/test_bluez.py)。这些需要新版 GitHub 产物。旧包只复测通用回放行为。

## 本轮接口与行为变化

以下变更已纳入 `d3bd4b0`。旧包不支持新选项或统计字段。解析监控响应时按字段名读取，允许末尾增加字段。

| 范围 | 原行为 | 当前契约与验收入口 |
|---|---|---|
| 常驻停机 | 在途写入可能一直等待，尾代由主线程同步写入 | [写线程](../../Project/Platform/Linux/storage/writer.cpp)串行完成在途和尾代。`NCU_STOP_MS` 默认 8000，停止超时退出 124。见[重启恢复](supervision.md#存储提交中断) |
| 事件调度 | 同毫秒反复执行完整业务 | [调度器](../../Project/RTE/scheduler.cpp)保留到期优先语义，纯路由可限量成批，车辆角色或信号撤销立即要求产品调度。`METRICS` 增加 `routing_only`、`frame_batches` 和 `frame_batch_peak`，详见[调度与端口回归](../verification/gateway-scheduling.md) |
| 周期转发 | 预留 256 个整帧槽，推进时重新查表 | [PduR](../../Project/BSW/Communication/pdur.cpp)只给周期规则分配样本，单纯限速只保存发送时间。`NETWORK` 增加 `limit_slots`、`periodic_slots`、`scans`、`missed`、`late_peak_ms`。表内引用归路由器所有，路由器不可复制 |
| 路由恢复 | 重启重读候选 | 版本化 service 默认写 `NCU_ROUTES` 路径加 `.active`，可指定 `NCU_ROUTE_STATE`。应对状态目录授予服务用户写权限。仅改候选文件不会激活新表，需发送 `CONFIG RELOAD`。参见[恢复约定](gateway-extensions.md#重载与失效) |
| 信号命名 | 单来源 | 唯一矩阵保留旧查询，多来源按通道绑定，使用 `SIGNAL A:Motion.Speed`。禁止车型角色冲突 |
| 故障位 | A 和 B | A 至 H 独立记录，诊断客户端须容纳 18 个 DTC 和 32 位故障掩码。出口计数包含周期和管理发送 |
| 记录仪 | 采集硬错误后停止 | [采集线程](../../Project/Platform/Linux/recorder/capture.cpp)按退避策略重建 RAW 套接字。新增状态见[记录仪说明](recorder.md) |
| RTE 查询 | 查询函数可清除故障历史和触发记录 | `Runtime::status() const` 返回独立字符串，调用方直接消费。`query` 只追加响应，`CLEAR`、`MARK` 由命令层分别调用 `clear_history`、`mark_recording`。台架语法保持不变 |
| 传输裁剪 | 完整产品始终编译全部驱动并链接两套 IP 客户端库 | [构建选项](../../CMakeLists.txt)支持分别关闭 HTTPS、MQTTS、实体 BLE。选择未编译通道时启动失败，禁止自动切换通道 |

## 验证结果和后续验收

[合成台架验证](../verification/review.md)已覆盖回执顺序、队列恢复、同刻撤销、换表、采集缺口、写盘失败和裁剪后的动态依赖。后续应在固定环境复测串行 SOME/IP 与双 vCAN P99，并在目标机以 1、2、8 通道分别比较 CPU、跳拍与丢帧。尚无量产或硬实时结论。
