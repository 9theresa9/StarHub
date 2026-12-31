# 车载以太网台架

示例沿用[快速开始](../../README.md#快速开始)中校验过的 `STARHUB_BIN` 目录。

当前提供 SOME/IP 车辆快照与 DoIP 诊断两个独立 TCP 端点。两者仅在 service 模式显式开启，默认绑定 IPv4 回环地址。SOME/IP 可单独绑定隔离的 VLAN 子接口。每个端点同时服务一个连接。使用隔离环境和合成数据，同机其他进程也能访问回环端口。DoIP 未部署身份认证，SOME/IP 的认证保护不提供保密性。

## 启动和观察

在测试终端运行以下命令。密钥仅用于本次台架，勿放入仓库。

```sh
umask 077
work=$(mktemp -d)
head -c 32 /dev/urandom > "$work/secoc.key"
NCU_BACKEND=service NCU_DOIP_PORT=13400 NCU_SOMEIP_PORT=30509 \
NCU_SECOC_KEY_FILE="$work/secoc.key" "$STARHUB_BIN/tbox"
```

另开终端执行 `printf 'IGN 1\nCAN A 123#100E\nCAN A 126#5000\nETH\n' | python3 tools/bench.py`。第一个信号是 36.00 km/h，第二个是 80% SOC。完整客户端编码、收发和断言见[以太网集成测试](../../tests/integration/test_ethernet.py)。

- 两端口可单独开启，取值 1024 至 65535，端口不能相同。SOME/IP 和密钥文件必须同时配置。
- `ETH` 经同 UID 的控制套接字查询使能位、进程内密钥代次、成功快照数、格式错误、鉴别失败、重放以及 CRC 和序号统计。认证计数只覆盖 SOME/IP。每个 TCP 端点分别记录完整帧数、批处理次数、超时和超长断开数。
- 热更新时在同一私有目录生成新文件，原子替换旧文件，再发送 `KEY RELOAD`。KeyM 校验文件所有者、组和其他用户权限、长度、非零值及与当前密钥和已加载 NvM 密钥的差异。成功后关闭旧 SOME/IP 连接，失败保留原密钥及连接。拒绝符号链接。文件内容没有密钥签发方认证，生产系统仍需受信任的密钥供应和吊销机制。
- Linux 适配层通过 epoll 按就绪事件收发，每连接固定预留 512 字节接收区和 4096 字节待发区。每轮最多读入 128 字节，加上前轮未完成的半帧，最多完成 16 帧。每份响应上限 256 字节。单帧含头不超过 512 字节，超限关闭连接。写阻塞时暂停该连接读入。5 秒没有完整帧或进入逻辑休眠时释放连接。半帧无法延长超时。无以太网到实车 CAN 的注入入口。

## SOME/IP 车辆快照

参照 [AUTOSAR SOME/IP](https://www.autosar.org/fileadmin/standards/R24-11/FO/AUTOSAR_FO_PRS_SOMEIPProtocol.pdf) 的 TCP 报文头。服务 ID 为 `5100`，请求类型 `00`，响应类型 `80`，协议版本与接口版本均为 1，返回码为 0。长度字段从客户端 ID 开始计数。响应回显请求的客户端 ID 与会话 ID。下列数据布局和方法号属于本项目。

| 方法 | 请求载荷 | 响应载荷 |
|---|---|---|
| 0001 | 空 | 当前连接的 16 字节随机挑战值，重复读取不会重置窗口 |
| 0002 | P05 头、选择字节 01、新鲜度、认证码 | P05 头、10 字节快照、新鲜度、认证码 |

快照按大端顺序包含车速 u16（0.01 km/h）、SOC u8（%）、充电状态 u8、电压 u16（mV）、当前故障位 u32。前三项无效时对应字段全 1。读取使用 RTE 当前采集值和 Dem 故障位。

1. [E2E Profile 5](https://www.autosar.org/fileadmin/standards/R22-11/FO/AUTOSAR_PRS_E2EProtocol.pdf) 使用偏移零，头为小端 CRC16 和 8 位计数器。多项式 1021，初值 FFFF，依次覆盖计数器、选择字节或快照、隐含的低字节在前的 Data ID。接收初值 FF，模 256 差值 1 至 4 可通过，差值 2 至 4 记录跨号。应答独立从 0 起计。窗口外需恢复正确序号或重连。
2. [SecOC](https://www.autosar.org/fileadmin/standards/R23-11/CP/AUTOSAR_CP_SWS_SecureOnboardCommunication.pdf) 的数据鉴别输入在本台架约定为大端 Data ID、连接挑战值、完整 SOME/IP 头、P05 块、大端 u64 新鲜度。默认请求 ID 为 0x5101，响应 ID 为 0x5102。启用 SOME/IP 时可成对设置十进制 `NCU_REQUEST_DATA_ID` 与 `NCU_RESPONSE_DATA_ID`（1 至 65534，不能相同），两端的 P05 与认证输入同时跟随对应方向的 ID。使用 [libsodium crypto_auth](https://doc.libsodium.org/secret-key_cryptography/secret-key_authentication) 的 32 字节认证码，密钥长度 32 字节。
3. 请求新鲜度从正数开始，严格递增，响应回显该值。服务先验认证码和新鲜度，再检查选择字节、CRC 和窗口。失败静默丢弃且不推进接收状态。每次新连接生成独立挑战值，客户端应核对应答的方向、挑战、会话和新鲜度。未实现持久化计数同步或主机厂 SecOC 配置。

## DoIP 只读诊断

参照 [AUTOSAR DoIP](https://www.autosar.org/fileadmin/standards/R24-11/CP/AUTOSAR_CP_SWS_DiagnosticOverIP.pdf)。协议版本与反码为 02 FD，默认逻辑地址为测试仪 0E00 和网关 1000，见[可替换的端口配置](../architecture/ports.md)。先发送 0005 默认路由激活，收到 0006 的成功码 10 后发送 8001。正常接收返回 8002，UDS 应答单独使用 8001。源地址、目标地址或路由状态错误返回 8003。示例使用十六进制字节。

```text
02 FD 00 05 00 00 00 07 0E 00 00 00 00 00 00
02 FD 80 01 00 00 00 07 0E 00 10 00 22 F1 86
```

连接独享 Dcm 会话。支持 10、19、22、3E 的[诊断子集](diagnostics.md)，单次 UDS 请求 1 至 64 字节。即使 UDS 抑制正响应，传输确认仍独立发出。未开放诊断写入、刷写、UDP 车辆发现或外网监听。

当前范围限于主机软件联调。尚缺车辆事件订阅、DoIP 完整连接管理、量产网络配置、硬件时间戳与时钟校准、车载 PHY、交换机和硬件在环验证，未完成 AUTOSAR 或 ISO 一致性认证。

## VLAN 和服务发现

`NCU_SD_PORT=30490` 随 SOME/IP 开启 UDP 服务发现。缺省仅支持 127.0.0.1 单播查询。绑定 VLAN 需同时指定 `NCU_VLAN_IFACE=ncu0.42` 与 `NCU_VLAN_ID=42`，用台架已有的 Linux 802.1Q 子接口及其私网 IPv4 地址。进程会核对内核 VID（1 至 4094），接口不存在、无地址、权限不足、标签不符时启动失败。修改地址或重建接口后需重启服务。DoIP 始终只监听回环。

在 VLAN 模式下，同接口还接收发往 239.192.0.1 的查询。按 [SOME/IP-SD 协议](https://www.autosar.org/fileadmin/standards/R24-11/FO/AUTOSAR_FO_PRS_SOMEIPServiceDiscoveryProtocol.pdf#page=48)实现单条 FindService，要求声明支持单播、服务号 5100、实例 1、版本 1.0。实例和版本支持全 1 通配。单播应答 OfferService 携带 3 秒 TTL 与 TCP IPv4 Endpoint Option。未实现周期性通告、VLAN 订阅和多实例。发现报文不参与 SecOC，使用隔离网络、交换机访问控制和合适的组播策略。

[Linux 适配层](../../Project/Platform/Linux/ethernet/server.cpp)向 BSW 提供只读请求视图和有界写入器。SOME/IP 直接写入应答区，P05 原位补头，SecOC 使用 [libsodium 分段接口](https://github.com/jedisct1/libsodium/blob/master/src/libsodium/include/sodium/crypto_auth_hmacsha512256.h)按顺序输入 ID、挑战值、正文。只在剩余半帧跨越批次时搬移输入。内核收发、Dcm 十六进制转换和遥测字符串仍有复制或分配。

## gPTP 观测

使用 [linuxptp 的 gPTP 配置说明](https://www.linuxptp.org/documentation/configs/gptp/)和[台架配置](../../config/linuxptp/gptp-bench.cfg)。时间报文走 VLAN 下层的 veth，使用 L2、P2P、transportSpecific 1 和软件时间戳。为虚拟接口强制开启 asCapable，实际硬件应恢复链路能力检测。[free_running](https://www.linuxptp.org/documentation/ptp4l/) 开启，测试还去掉了修改系统时钟的能力。应用超时始终使用单调时钟。

[测试脚本](../../tools/test-ethernet.sh)在独立网络和挂载命名空间中启动两端 ptp4l。通过 [pmc 查询](../../tools/gptp-status.sh)观察端口角色、主时钟、Sync 接收时间和报文统计。可用 `tools/gptp-status.sh /run/ptp4lro` 查询已有的本机只读管理套接字。收到 Sync 只说明报文可达，不能据此确认时钟锁定或达到精度指标。

## 回环单订阅实验

在以上回环 SOME/IP 与 SD 配置上同时增加 `NCU_SD_EVENTGROUP=2`、`NCU_SD_EVENT=32769`。两项分别接受十进制 1 至 65534、32768 至 65534，缺任一项、未启用发现或指定 VLAN 时拒绝启动。缺省关闭时仍只处理 FindService。

[Discovery](../../Project/BSW/Communication/sd.cpp) 的条目字段参照 [AUTOSAR FO R23-11 的 Eventgroup Entry](https://www.autosar.org/fileadmin/standards/R23-11/FO/AUTOSAR_FO_PRS_SOMEIPServiceDiscoveryProtocol.pdf#page=25)。台架只接受单条 0x06、实例 1、主版本 1 和单个 IPv4 UDP 端点选项。地址必须是 127.0.0.1，端口必须等于发送方实际源端口且至少为 1024。计数器与端口共同标识唯一订阅。1 至 30 秒租期可续期。0x07 确认回显组号和计数器，容量冲突或期限超限时确认中的 TTL 为零。格式错误或端点不匹配时丢弃。当前订阅方发送零 TTL 可取消，不回包。睡眠或超时清空槽位。

[DiscoverySocket](../../Project/Platform/Linux/ethernet/network.cpp) 在确认发送成功后才启用心跳。默认每 500 ms 最多发送一个空载 SOME/IP 通知。启用回环订阅时可用 `NCU_SD_HEARTBEAT_MS` 选择 100 至 999 ms 的周期，用 `NCU_SD_TTL_SEC` 缩小租期上限（1 至 30 秒，默认 30），不改变服务发现 Offer 的 TTL。通知从发现套接字发往同一回环端点，不含车辆信号，没有额外线程及重试队列。ETH 报告 subscribed、heartbeats、sd_drops。此实验没有订阅鉴权，也没有实现通用事件发布、组播分发和多用户订阅。原有认证快照仍只走 TCP。

先读[合成时间测试](../../tests/unit/test_protocols.cpp)，再对照[独立字节编码与套接字测试](../../tests/integration/test_ethernet.py)。上述合成测试已在 [Linux NCU 53018623080](../verification/review.md) 通过。仍需外部协议栈互操作验证。
