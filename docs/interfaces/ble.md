# BLE 通信与外设采集

示例沿用[快速开始](../../README.md#快速开始)中校验过的 `STARHUB_BIN` 目录。

## GATT 业务传输

使用[统一会话](communication.md)，T-Box 作为 GATT 客户端。对端需作为 GATT 服务端提供项目专用的可读写特征。配置示例中的地址、特征路径和密钥文件需要替换。首次配对和信任设置由系统完成。

```sh
export NCU_BACKEND=service NCU_TRANSPORT=ble NCU_DEVICE_ID=car01
export NCU_OUTBOX=/var/lib/ncu/car01.queue NCU_KEY_FILE=/etc/ncu/outbox.key
export NCU_BLE_ADAPTER=0 NCU_BLE_DEVICE=AA:BB:CC:DD:EE:FF
export NCU_BLE_ENDPOINT=service000a/char000b NCU_BLE_KEY=/etc/ncu/ble.key
"$STARHUB_BIN/tbox"
```

另一终端使用 `printf 'COMM\nSTATUS\n' | python3 tools/bench.py`。`NCU_BLE_KEY` 为双方预置的独立 32 字节随机密钥文件，使用绝对路径，进程用户持有，权限 0600。不要复用存储密钥。发布时必须另外落实密钥分发和轮换。BLE 不使用 TLS 换证。该模式不会自动读取电量。

[适配器](../../Project/Platform/Linux/ble/gatt.cpp)使用 [BlueZ Device1](https://bluez.readthedocs.io/en/latest/device-api/) 检查配对、信任、封禁和服务状态。`NCU_BLE_ENDPOINT` 是配置设备对象下的相对路径，格式为 service 加四位十六进制数、斜杠、char 加四位十六进制数。特征 UUID 必须为 `95bda94e-e2ee-40bd-8315-d5c7717006ca`。没有自动发现其他设备或任意特征写入入口。

### 对端约定

1. 业务明文与 HTTPS、MQTTS 完全相同。请求和回执分别调用[现有 Csm](../../Project/BSW/Security/csm.cpp)的 libsodium secretbox 保护，二进制布局为四个 ASCII 字节 NCU1、24 字节随机 nonce、16 字节认证标签及密文。每次加密使用新 nonce。
2. 通过 [GattCharacteristic1.WriteValue](https://bluez.readthedocs.io/en/latest/gatt-api/) 逐片写入，type 为 request。每片头两个字节分别是从零开始的片号和总片数。每片负载最多 min(MTU − 5, 510) 字节，未知 MTU 时按 23 计算。收到第零片时清除旧缓存，严格顺序重组后验证完整密文。
3. 对端准备好回执前，ReadValue 返回空字节数组。就绪后返回完整加密回执，最多 300 字节。小 MTU 对端需支持长读。轮询间隔 50 ms，交换预算 2200 ms，阻塞中的总线调用可能延迟返回。ATT 应答只代表分片送达。认证失败、超时、请求 ID 或序号不匹配都不会删除记录。
4. 使用[隔离测试中的对端](../../tests/integration/test_bluez.py)核对分片和回执。当前测试使用模拟 BlueZ 和真实系统总线库，真实无线环境、手机平台的 GATT 服务支持及后台保活仍需联调。

## 可选的外设电量采集

默认关闭。当前 T-Box 作为客户端读取一台设备的电量。部署前在系统 BlueZ 中完成配对和信任配置，使用设备身份地址。先确认指定控制器下能看到 [Device1](https://bluez.readthedocs.io/en/latest/device-api/) 和 [Battery1](https://bluez.readthedocs.io/en/latest/battery-api/) 的 Percentage 属性。以下地址为示例。

```sh
NCU_BACKEND=service NCU_BLE=bluez NCU_BLE_ADAPTER=0 \
  NCU_BLE_DEVICE=AA:BB:CC:DD:EE:FF "$STARHUB_BIN/tbox"
```

另一终端运行 `printf 'PERIPHERAL\n' | python3 tools/bench.py`。设备地址要求大写十六进制，适配器编号为 0 至 255，默认 0。设备地址不会通过查询输出。当前实现读取 BlueZ 提供的电量，无法由此判断设备的实际无线承载或测量时间。

### 电量数据路径和故障

[BlueZ 适配器](../../Project/Platform/Linux/ble/bluez.cpp)只访问配置的设备路径。设备必须已配对、已信任且未被阻止。未连接时可调用 Device1.Connect，由 BlueZ 选择连接承载和服务。不会主动扫描、创建配对、写特征或断开其他进程使用的连接。系统总线授权由部署方管理。

工作线程最多处理一个在途请求，单次 D-Bus 方法超时 500 ms。成功后每 5 秒轮询，未就绪或失败后重试间隔由 1 秒倍增至 30 秒。休眠时停止轮询并丢弃在途结果。RTE 向[应用组件](../../Project/Application/peripheral_service/peripheral_service.cpp)交付电量，连续 15 秒没有新有效观测时过期。读到 15% 及以下时 low=1，回升到 20% 时清零。电量不参与控制或车辆动力电池 SOC 计算。

| PERIPHERAL state | 含义 |
|---|---|
| DISABLED / SLEEP | 功能关闭或应用休眠 |
| OFFLINE / BLOCKED | 暂无连接状态或未通过设备授权检查 |
| WAITING | 已请求连接或服务尚未就绪 |
| READY | battery 为 0 至 100，samples 为累计有效观测次数 |
| STALE / ERROR | 观测过期或读取失败，failures 统计读取错误 |

只有 READY 的数值有效，其他状态下 battery=-1 且 low=0。样例阈值与轮询周期需要按传感器和整车功耗目标标定。

### 电量回放

```sh
printf 'PERIPHERAL UP\nPERIPHERAL SAMPLE 12\nPERIPHERAL\nTICK 15000\nPERIPHERAL\nPERIPHERAL DOWN\nPERIPHERAL\n' | NCU_BLE=virtual "$STARHUB_BIN/tbox"
```

依次得到 READY、STALE 和 OFFLINE。仅 virtual 接受 UP、SAMPLE 和 DOWN，SAMPLE 表示一次成功观测，可直接进入 READY。GitHub 的[隔离总线测试](../../tests/integration/test_bluez.py)模拟 BlueZ 属性和连接方法，验证授权、重连和异常值。实际无线距离、干扰、配对密钥管理和休眠功耗仍需实车硬件验证。
