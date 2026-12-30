# BLE 外设电量

## 使用

默认关闭。当前 T-Box 作为客户端读取一台设备的电量。部署前在系统 BlueZ 中完成配对和信任配置，使用设备身份地址。先确认指定控制器下能看到 [Device1](https://bluez.readthedocs.io/en/latest/device-api/) 和 [Battery1](https://bluez.readthedocs.io/en/latest/battery-api/) 的 Percentage 属性。以下地址为示例。

```sh
NCU_BACKEND=service NCU_BLE=bluez NCU_BLE_ADAPTER=0 \
  NCU_BLE_DEVICE=AA:BB:CC:DD:EE:FF ./dist/tbox
```

另一终端运行 `printf 'BLE\n' | python3 tools/bench.py`。设备地址要求大写十六进制，适配器编号为 0 至 255，默认 0。设备地址不会通过查询输出。当前实现读取 BlueZ 提供的电量，无法由此判断设备的实际无线承载或测量时间。暂未实现手机连接、广播、通用 GATT 特征读写和数字钥匙。

## 数据路径和故障

[BlueZ 适配器](../../Project/Platform/Linux/ble/bluez.cpp)只访问配置的设备路径。设备必须已配对、已信任且未被阻止。未连接时可调用 Device1.Connect，由 BlueZ 选择连接承载和服务。不会主动扫描、创建配对、写特征或断开其他进程使用的连接。系统总线授权由部署方管理。

工作线程最多处理一个在途请求，单次 D-Bus 方法超时 500 ms。成功后每 5 秒轮询，未就绪或失败后重试间隔由 1 秒倍增至 30 秒。休眠时停止轮询并丢弃在途结果。RTE 向[应用组件](../../Project/Application/ble_service/ble_service.cpp)交付电量，连续 15 秒没有新有效观测时过期。读到 15% 及以下时 low=1，回升到 20% 时清零。电量不参与控制或车辆动力电池 SOC 计算。

| BLE state | 含义 |
|---|---|
| DISABLED / SLEEP | 功能关闭或应用休眠 |
| OFFLINE / BLOCKED | 暂无连接状态或未通过设备授权检查 |
| WAITING | 已请求连接或服务尚未就绪 |
| READY | battery 为 0 至 100，samples 为累计有效观测次数 |
| STALE / ERROR | 观测过期或读取失败，failures 统计读取错误 |

只有 READY 的数值有效，其他状态下 battery=-1 且 low=0。样例阈值与轮询周期需要按传感器和整车功耗目标标定。

## 无硬件回放

```sh
printf 'BLE UP\nBLE SAMPLE 12\nBLE\nTICK 15000\nBLE\nBLE DOWN\nBLE\n' | NCU_BLE=virtual ./dist/tbox
```

依次得到 READY、STALE 和 OFFLINE。仅 virtual 接受 UP、SAMPLE 和 DOWN，SAMPLE 表示一次成功观测，可直接进入 READY。GitHub 的[隔离总线测试](../../tests/integration/test_bluez.py)模拟 BlueZ 属性和连接方法，验证授权、重连和异常值。实际无线距离、干扰、配对密钥管理和休眠功耗仍需实车硬件验证。
