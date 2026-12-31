# 电源、行程与蜂窝承载

示例沿用[快速开始](../../README.md#快速开始)中校验过的 `STARHUB_BIN` 目录。

## 电源状态

[BswM](../../Project/BSW/System/bswm.cpp)保留驻车、行驶、逻辑休眠三种模式。命令与阈值仅用于合成的 12 V 乘用车台架。未驱动 PMIC、GPIO 或 Linux 系统休眠。

| 输入 | 行为 |
|---|---|
| IGN 1 / IGN 0 | 点火开始行程，熄火发布 TRIP_END，保留本次行程统计 |
| ACC 1 / ACC 0 | 附件电源保持唤醒，断开后重新计时 |
| BAT 毫伏值 | 低于 9000 或高于 16000 立即报供电异常，持续 2 秒进入供电保护。恢复到 10000 至 15500 后稳定 5 秒解除保护 |
| WAKE CAN / WAKE CELL | 由台架模拟已确认的总线或蜂窝唤醒源。保护期间拒绝，普通报文不能自行唤醒应用 |
| WAKE_TIMER 毫秒 | 一次性定时唤醒，最多 60000，0 取消。到期未休眠或受保护时跳过 |
| POWER | 查看模式、ACC、保护位、唤醒源、睡眠和唤醒计数以及定时截止值 |

驻车空闲 30 秒后休眠，存在在途上报时最多再等 5 秒。供电保护可越过 ACC 和上报等待，行驶、SOS 和进行中的升级仍有互锁。休眠时清空实时观测并撤销云会话，记录仪保持采集。配置 NCU_OUTBOX 后，原有 NvM 路径逐次提交待传记录和诊断历史，SIGTERM 正常退出时再提交。没有保存未结束行程的全部运行状态。

`TRIP` 增加有效车速覆盖的行驶与静止时间、最高速度和超速次数。无效或超时区间不计距离。持续达到 120 km/h 满 1 秒上报 OVERSPEED，回落到 115 km/h 或信号失效后重新布防。电池告警从非零恢复到零发布 ALARM_CLEAR。行程结束和告警进入原有 64 条离线队列，队满会拒绝新记录并计数。阈值不代表任何市场的法定限速。

## 虚拟模组

```sh
NCU_MODEM=virtual "$STARHUB_BIN/tbox" <<'INPUT'
CELL NO_SIM
CELL
CELL LTE 60
CELL UP
LOGIN_OK
CAN A 123#0102
CELL DOWN
CELL NR 65
TICK 1000
CELL UP
LOGIN_OK
ACK 1
CELL
STATUS
INPUT
```

`CELL` 返回承载状态、4G/5G、信号质量、拨号次数、失败次数和下次允许重试的单调时间。虚拟模式还支持 LOCKED、SEARCH、FAIL。LTE 与 NR 接受 0 至 100 的质量值。低于 15 抑制新拨号，回升至 25 后恢复。已连接时弱网进入 DEGRADED，保持承载。拨号超时 30 秒，失败从 1 秒起指数退避，上限 60 秒。云平台仍单独验证登录及每条记录的 ACK。未配置模组时沿用原有链路策略。

## Linux 实机接入

预先在 NetworkManager 中配置蜂窝连接、APN 和授权。由主机管理员完成 SIM 解锁和网络路由。程序不保存 PIN、账号或口令。实机模式仅供 service 使用，命令中的接口名和小写连接 UUID 由设备提供。

```sh
NCU_BACKEND=service NCU_MODEM=networkmanager \
NCU_MODEM_IFACE="$WWAN_INTERFACE" NCU_MODEM_UUID="$PROFILE_UUID" "$STARHUB_BIN/tbox"
```

[Linux 适配器](../../Project/Platform/Linux/modem/manager.cpp)通过系统 D-Bus 在后台线程读取 [NetworkManager 设备](https://networkmanager.dev/docs/api/latest/gdbus-org.freedesktop.NetworkManager.Device.html)和 [ModemManager 状态](https://www.freedesktop.org/software/ModemManager/api/latest/gdbus-org.freedesktop.ModemManager1.Modem.html)。要求设备 Udi 能解析为 ModemManager 对象路径。设备标识、信号、注册和承载每秒检查，6 秒无有效观测撤销可用状态。仅允许[激活指定连接](https://networkmanager.dev/docs/api/latest/gdbus-org.freedesktop.NetworkManager.html)，发现其他 UUID 占用设备时进入 BUSY。退出和睡眠时尝试释放由此进程激活且归属仍可确认的连接。

启用蜂窝策略后禁用 LINK 注入，实机模式拒绝模拟注册和上线。云端请求仍循系统路由，若要求只能走蜂窝接口，需另配主机策略路由。未验证实体 SIM、运营商网络、基站切换和具体厂商模组。
