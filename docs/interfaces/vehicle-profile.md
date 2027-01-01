# 乘用车信号接口

示例沿用[快速开始](../../README.md#快速开始)中校验过的 `STARHUB_BIN` 目录。

[配置表](../../Project/Config/vehicle_profile/generic.cpp) 和 [Com](../../Project/BSW/Communication/com.cpp) 定义合成车型。默认 A 到 B，允许独立替换[路由与接口](routing.md)。使用标准数据帧，错误帧单独处理，扩展帧和远程帧不转发。

| ID | 路由组 | 长度 | 字段 | 范围与有效期 |
|---|---|---|---|---|
| 123 | DRIVE | 2 | Intel start 0，16 位，车速单位 0.01 km/h | 0 至 30000，2 秒 |
| 125 | BODY | 2 | 仅转发 | 无应用样本 |
| 126 | ENERGY | 2 | Intel start 0，8 位 SOC，start 8，8 位告警 | SOC 0 至 100，告警掩码 0 至 7，5 秒 |
| 127 | ENERGY | 1 | Intel start 0，8 位充电状态 | 0 至 3，5 秒 |

Field 支持 1 至 32 位的有符号与无符号字段。Intel 起始位为最低位，位号递增。Motorola 起始位为最高位，按位号递减，到 bit 0 后跳转到下一字节的 bit 7。按补码扩展后计算 `trunc(raw × factor / divisor) + offset`，中间运算为 64 位，返回 32 位有符号整数。无效位宽、字段越界、比例为零、换算溢出均拒绝。

`123#0102` 对应车速 5.13 km/h。组启用时匹配报文先请求转发一次，然后独立采集。关组期间已匹配且长度正确的帧计入 blocked，仍允许本地采集。逻辑休眠时所有组暂停转发和采集。物理值越界会撤销相应样本并报告信号故障。车速失效时里程积分截断到有效期末。

换车型时在配置表中调整标识、路由组、长度、信号和比例，新增业务语义需同时扩展 [RTE 类型](../../Project/RTE/ports.hpp) 与应用消费者。[字段测试](../../tests/unit/test_signals.cpp) 覆盖跨字节、符号、范围、重复及错误配置。尚无复用选择器、信号 CRC 和滚动计数器。

## 导入车型 DBC

`gateway_core` 和 `tbox` 启动时按内容识别 `NCU_SIGNALS` 或 `NCU_SIGNALS_A` 至 `NCU_SIGNALS_H` 指定的 DBC 与 NCU2。[加载器](../../Project/Platform/Linux/can/matrices.hpp)可注入 `DbcReader`，一次读取同时生成采集矩阵和报文目录。解析不进入逐帧路径。参见[按报文名配置白名单](routing.md#按-dbc-报文名配置白名单)。

[内置解析器](../../Project/BSW/Communication/dbc.cpp)支持标准 DBC 的经典 CAN 整数信号子集。每份文件最多 2 MiB，每行最多 4096 字节，最多 2048 个唯一的 11 位 ID、4096 个信号。每行一条声明，支持常用文件头、`BO_`、`SG_`、单行 `CM_` 和信号 `VAL_`。注释与枚举标签不参与计算。信号全名最长 96 个 ASCII 字符。按 Intel 或 Motorola 位序提取 1 至 32 位整数，应用符号、比例、偏移和物理范围。所有信号均为 `raw`，有效期 5000 ms，替代值 −1，不自动绑定车辆业务角色。

直读 DBC 时，`[0|0]` 按未声明物理上下限处理，与离线导入工具一样使用 `-1e100` 和 `1e100` 作为边界。其他范围按闭区间校验。已有 `NCU2` 文件中显式写入的两个零仍表示只允许物理值 0。

重复名称或 ID、位段重叠或越界、非有限数值、零比例、非法语法和未支持的声明会导致启动失败。扩展帧、复用信号、浮点信号及属性声明不在直读范围。CAN FD 或需指定业务角色、超时及替代值时，请继续使用下方离线转换路径。

[离线工具](../../tools/import_dbc.py)使用 [cantools 40.2.1](https://pypi.org/project/cantools/40.2.1/) 解析 DBC。该路径在运行时使用生成的文本矩阵。导出格式为 `NCU2`，每行末尾的 0 表示经典 CAN，1 表示 CAN FD。请配合包含[接口变更](migration.md)的新版 GitHub 产物验证，旧基线包不能读取此样例。

```sh
NCU_SIGNALS=tests/fixtures/passenger.signals "$STARHUB_BIN/tbox" <<'INPUT'
CAN A 321#100EFFF6
SIGNAL Motion.Speed
SIGNAL Motion.Temperature
CAN A 322#500102
STATUS
TICK 500
SIGNAL Motion.Speed
INPUT
```

预期车速 36 km/h，温度 −15 °C，SOC 80%，充电状态 2。500 ms 后车速质量为 STALE，查询替代值为 0，但应用会撤销该车速，里程不再累计。导出示例表的命令如下，需在安装了 cantools 的独立 Python 环境中运行。

```sh
python3 tools/import_dbc.py tests/fixtures/passenger.dbc /tmp/passenger.signals --map tests/fixtures/passenger.json
```

- [绑定示例](../../tests/fixtures/passenger.json)按消息名和信号名指定 role、timeout_ms 和 fallback。未指定绑定时所有信号均可按名称查询，业务角色需要显式绑定。
- speed 使用 km/h，换算后四舍五入至 0.01 km/h。soc 使用百分比，charge 与 alarms 为无量纲整数。各角色全局唯一。告警与 SOC 必须在同一帧且有效期一致。有效期 1 至 60000 ms。
- [运行时矩阵](../../Project/BSW/Communication/database.cpp)支持最多 4096 个信号，文件最大 2 MiB。每条消息为 11 位标准 ID。经典帧为 1 至 8 字节，明确标记的 FD 消息可使用合法长度至 64 字节，见[FD 矩阵](gateway-extensions.md#车型配置生成)。支持多信号、Intel、Motorola、有符号整数和浮点比例。拒绝复用、扩展帧、浮点原始字段、重叠位及超出 32 位的信号。文件错误时启动失败。
- `SIGNAL 消息.信号` 输出 MISSING、VALID、INVALID 或 STALE。只有 VALID 参与应用计算，其他质量返回绑定的替代值，默认 −1。
- 启用导入表后替换默认合成矩阵，未设置显式许可时只采集，命中帧计入 observed。使用 `NCU_ROUTES` 可独立配置采集与转发。独立[整车记录仪](recorder.md)仍捕获可见原始流量。
