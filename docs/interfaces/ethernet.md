# 车载以太网台架

当前提供 SOME/IP 车辆快照与 DoIP 诊断两个独立 TCP 端点。两者仅在 service 模式显式开启，固定绑定 IPv4 回环地址。每个端点同时服务一个连接。使用隔离环境和合成数据，同机其他进程也能访问回环端口。DoIP 未部署身份认证，SOME/IP 的认证保护不提供保密性。

## 启动和观察

从 GitHub 下载并校验当前版本后，在测试终端运行以下命令。密钥仅用于本次台架，勿放入仓库。

```sh
umask 077
work=$(mktemp -d)
head -c 32 /dev/urandom > "$work/secoc.key"
NCU_BACKEND=service NCU_DOIP_PORT=13400 NCU_SOMEIP_PORT=30509 \
NCU_SECOC_KEY_FILE="$work/secoc.key" ./dist/tbox
```

另开终端执行 `printf 'IGN 1\nCAN A 123#100E\nCAN A 126#5000\nETH\n' | python3 tools/bench.py`。第一个信号是 36.00 km/h，第二个是 80% SOC。完整客户端编码、收发和断言见[以太网集成测试](../../tests/integration/test_ethernet.py)。

- 两端口可单独开启，取值 1024 至 65535，端口不能相同。SOME/IP 和密钥文件必须同时配置。
- `ETH` 经同 UID 的控制套接字查询使能位、进程内密钥代次、成功快照数、格式错误、鉴别失败、重放以及 CRC 和序号统计。统计范围为 SOME/IP。
- 热更新时在同一私有目录生成新文件，原子替换旧文件，再发送 `KEY RELOAD`。KeyM 校验文件所有者、组和其他用户权限、长度、非零值及与当前密钥和已加载 NvM 密钥的差异。成功后关闭旧 SOME/IP 连接，失败保留原密钥及连接。拒绝符号链接。文件内容没有密钥签发方认证，生产系统仍需受信任的密钥供应和吊销机制。
- Linux 适配层通过 epoll 按就绪事件收发，每次最多处理一帧。单帧含头不超过 512 字节，超限关闭连接。写阻塞时暂停该连接读入。5 秒没有完整帧或进入逻辑休眠时释放连接。半帧无法延长超时。无以太网到实车 CAN 的注入入口。

## SOME/IP 车辆快照

参照 [AUTOSAR SOME/IP](https://www.autosar.org/fileadmin/standards/R24-11/FO/AUTOSAR_FO_PRS_SOMEIPProtocol.pdf) 的 TCP 报文头。服务 ID 为 `5100`，请求类型 `00`，响应类型 `80`，协议版本与接口版本均为 1，返回码为 0。长度字段从客户端 ID 开始计数。响应回显请求的客户端 ID 与会话 ID。下列数据布局和方法号属于本项目。

| 方法 | 请求载荷 | 响应载荷 |
|---|---|---|
| 0001 | 空 | 当前连接的 16 字节随机挑战值，重复读取不会重置窗口 |
| 0002 | P05 头、选择字节 01、新鲜度、认证码 | P05 头、10 字节快照、新鲜度、认证码 |

快照按大端顺序包含车速 u16（0.01 km/h）、SOC u8（%）、充电状态 u8、电压 u16（mV）、当前故障位 u32。前三项无效时对应字段全 1。读取使用 RTE 当前采集值和 Dem 故障位。

1. [E2E Profile 5](https://www.autosar.org/fileadmin/standards/R22-11/FO/AUTOSAR_PRS_E2EProtocol.pdf) 使用偏移零，头为小端 CRC16 和 8 位计数器。多项式 1021，初值 FFFF，依次覆盖计数器、选择字节或快照、隐含的低字节在前的 Data ID。接收初值 FF，模 256 差值 1 至 4 可通过，差值 2 至 4 记录跨号。应答独立从 0 起计。窗口外需恢复正确序号或重连。
2. [SecOC](https://www.autosar.org/fileadmin/standards/R23-11/CP/AUTOSAR_CP_SWS_SecureOnboardCommunication.pdf) 的数据鉴别输入在本台架约定为大端 Data ID、连接挑战值、完整 SOME/IP 头、P05 块、大端 u64 新鲜度。请求 ID 为 5101，响应 ID 为 5102。使用 [libsodium crypto_auth](https://doc.libsodium.org/secret-key_cryptography/secret-key_authentication) 的 32 字节认证码，密钥长度 32 字节。
3. 请求新鲜度从正数开始，严格递增，响应回显该值。服务先验认证码和新鲜度，再检查选择字节、CRC 和窗口。失败静默丢弃且不推进接收状态。每次新连接生成独立挑战值，客户端应核对应答的方向、挑战、会话和新鲜度。未实现持久化计数同步或主机厂 SecOC 配置。

## DoIP 只读诊断

参照 [AUTOSAR DoIP](https://www.autosar.org/fileadmin/standards/R24-11/CP/AUTOSAR_CP_SWS_DiagnosticOverIP.pdf)。协议版本与反码为 02 FD，逻辑地址为测试仪 0E00 和网关 1000。先发送 0005 默认路由激活，收到 0006 的成功码 10 后发送 8001。正常接收返回 8002，UDS 应答单独使用 8001。源地址、目标地址或路由状态错误返回 8003。示例使用十六进制字节。

```text
02 FD 00 05 00 00 00 07 0E 00 00 00 00 00 00
02 FD 80 01 00 00 00 07 0E 00 10 00 22 F1 86
```

连接独享 Dcm 会话。支持 10、19、22、3E 的[诊断子集](diagnostics.md)，单次 UDS 请求 1 至 64 字节。即使 UDS 抑制正响应，传输确认仍独立发出。未开放诊断写入、刷写、UDP 车辆发现或外网监听。

当前范围限于主机软件联调。尚缺 SOME/IP-SD、DoIP 完整连接管理、整车地址与 VLAN 规划、时间同步、车载 PHY、交换机和硬件在环验证，未完成 AUTOSAR 或 ISO 一致性认证。
