# T-Box 云通信与身份配置

当前提供可替换的台架协议 NCU1，供不同市场共用。现有车型信号、平台登录和 NvM 补传逻辑保持独立。云链接收的唯一输入是针对本次请求的业务回执，不接受车辆控制、诊断写入或升级指令。

## 启用方式

默认关闭联网。启用时选择一种传输方式，使用独占的空存储目录。以下示例中的服务地址和文件路径需要由部署方提供。实际密钥、证书和队列都放在 Git 仓库以外。

```sh
export NCU_BACKEND=service NCU_CLOUD=https
export NCU_CLOUD_HOST=telemetry.example.invalid NCU_DEVICE_ID=car01
export NCU_TLS_CA=/etc/ncu/trust.pem NCU_TLS_CERT=/etc/ncu/car01.pem
export NCU_TLS_KEY=/etc/ncu/car01.key
export NCU_KEY_FILE=/etc/ncu/outbox.key NCU_OUTBOX=/var/lib/ncu/car01.queue
./dist/tbox
```

| 变量 | 约定 |
|---|---|
| NCU_CLOUD | https 或 mqtts，必须使用 service。漏配模式但存在其他云参数时启动失败 |
| NCU_CLOUD_HOST、NCU_CLOUD_PORT | DNS 名或 IPv4 地址，不能含协议、路径或用户名。端口 1 至 65535，默认分别为 443、8883 |
| NCU_DEVICE_ID | 1 至 48 位 ASCII 字母、数字、下划线或短横线，必须与设备证书唯一 CN 一致 |
| NCU_TLS_CA | 验证服务端证书的 PEM 信任文件 |
| NCU_TLS_CERT、NCU_TLS_KEY | 设备证书链与对应的 PEM 私钥。当前要求无需交互密码的私钥。私钥须由服务用户独占，权限建议 0600 |
| NCU_TLS_RELOAD_SEC | 清醒期间自动检查凭据文件的间隔，默认 60 秒。允许 5 至 60 秒，0 只关闭自动检查，不关闭有效期校验 |
| NCU_OUTBOX、NCU_KEY_FILE | 云模式强制加密持久化。使用独立的 32 字节原始存储密钥，详见[主机配置](host.md) |
| NCU_CLOUD_LOCATION | 默认 0，移除当前位置和 SOS 上报记录末尾的经纬度。1 才允许发送精确坐标，包括积压记录。加密队列仍可能保留坐标 |

TLS 文件均要求绝对路径、常规文件、无组或其他用户写权限。私钥不允许多重硬链接。请保护上级目录，使用可信系统时间。已支持[在线换证](#在线换证)。当前未接 HSM、自动签发或吊销服务。加密队列内部绑定设备号，与旧版离线队列隔离。更换设备号或切换离线模式需使用不同的队列路径。域名和环境不在绑定范围内，切换测试与生产端点时务必独立配置队列和存储密钥。

## 在线换证

适用于 HTTPS 和 MQTTS。服务在启动及重载时从原路径读取 CA、客户端证书链、私钥。每项上限 1 MiB。Linux 需要支持 [memfd 文件封印](https://man7.org/linux/man-pages/man2/memfd_create.2.html) 和 /proc/self/fd。程序从同一打开的描述符检查权限和复制内容，再封印副本供 OpenSSL 和传输库读取。校验通过的旧凭据在进程内保留，直到候选身份通过业务登录。该机制不能替代硬件密钥隔离。

1. 用本机同 UID 台架客户端 `python3 tools/bench.py` 输入 `CERT`。设备叶证书剩余时间不超过 30 天时 state=EXPIRING，尚未生效、已过期或无法读取可信时间时 state=INVALID。seconds_left 单位为秒。状态可用于监控采集，当前没有外部告警推送。
2. 在受信目录备份可用版本，把新文件完整写到同一文件系统的临时位置，设置私钥权限后再替换原路径。建议通过一次原子目录切换发布整套文件。不要就地覆盖。设备号、服务地址及存储密钥保持不变。
3. 等待自动检查，或输入 `CERT RELOAD`，也可向云服务进程发送 SIGHUP。请求返回 OK 仅表示已排队，校验或登录期间再次请求会被拒绝。控制接口不接收文件路径、证书或密钥。休眠期间不建立连接，唤醒后再处理检查结果。
4. 再次查询 `CERT`，确认 reload=applied 且 generation 增加。通过 `STATUS` 查看 session=2 及待确认队列。每次启动 generation 从 1 开始。

| reload | 处理结果 |
|---|---|
| idle / checking | 尚未检查或云线程正在读取文件 |
| unchanged | 设备号、inode 和文件状态变更时间均未变化，不重建会话 |
| invalid | 文件、权限、有效期、CN 或密钥配对检查失败，保留原会话 |
| probing | 新凭据完成本地校验，使用独立 TLS 连接重新登录。暂停上报，旧会话迟到的回执不再生效 |
| applied | 平台确认新登录，启用新身份并补传待确认的记录 |
| rolled_back | 新登录失败，尝试用旧身份重新登录。若旧身份也已过期，继续离线排队 |

证书有效期按 UTC 墙钟检查，自动检查调度使用单调时间。已失效的身份停止发送新请求，NvM 的 64 条上限仍然适用。已发送的请求无法撤回，服务端应按设备和序号去重。failures 记录本次启动以来的换证失败数。**回退只发生在进程内**，程序不改写部署文件。失败后应修正磁盘文件或恢复备份，再确认可用。磁盘上的证书无效时重启会失败。服务端信任链和设备权限仍由 TLS 对端及云平台验证。

## 端点及回执

- HTTPS 使用 POST `/v1/devices/{device}/events`，原始 ASCII 正文，响应要求 HTTP 200 和完全匹配的正文，最多 256 字节。禁用代理和重定向，连接时限 1200 ms、单次请求时限 2200 ms。验证 [服务名称](https://curl.se/libcurl/c/CURLOPT_SSL_VERIFYHOST.html) 和 [受信证书链](https://curl.se/libcurl/c/CURLOPT_SSL_VERIFYPEER.html)。
- MQTTS 使用设备号作为客户端 ID，订阅 `ncu/v1/{device}/ack` 后向 `ncu/v1/{device}/events` 发布。两个方向均为 QoS 1，禁止保留回执。客户端每次等待订阅与回执共 2200 ms。服务端需启用[客户端证书验证](https://mosquitto.org/man/mosquitto-conf-5.html)，按证书身份限制主题权限。设备只能发布自己的事件并订阅自己的回执，只有受信平台服务可以发布回执。Broker 投递确认不会引起 NvM 出队。
- 服务端必须将客户端证书身份绑定到路径、主题和报文设备号，按设备号和上报序号幂等处理。持久化成功后才发送业务确认。重发同一序号时仍须按当次请求 ID 回复。当前协议提供至少一次投递所需的补传机制，队列容量和设备断电仍可能导致数据丢失。

每条消息均以单个 ASCII 空格分隔，不附加换行。下表中的 `id` 为每次请求用 OpenSSL 生成的 16 字节随机数，编码为 32 位小写十六进制。seq 和 retry 均为十进制。

| 请求 | 对应回执 |
|---|---|
| `NCU1 car01 id LOGIN` | `NCU1 car01 id LOGIN_OK` |
| `NCU1 car01 id HEARTBEAT` | `NCU1 car01 id PONG` |
| `NCU1 car01 id UPLOAD seq retry record` | `NCU1 car01 id ACK seq` |

## 运行与异常处理

[Runtime](../../Project/RTE/runtime.cpp) 产生类型化请求，事件线程先提交 NvM，再向[云线程](../../Project/Platform/Linux/cloud/client.cpp)交付副本。网络线程经有界队列返回结果，不能直接修改业务状态。断线后登录退避从 1 秒递增至 30 秒。业务 ACK 超时后按原有 3 秒周期重试，最多重试三次。休眠时撤销会话并忽略旧代回执，已发出的请求可能已在服务端生效。

用 `CLOUD` 查看协议、确认次数、拒绝次数和失败次数，用 `STATUS` 检查 session、depth、acked、timeouts。确认次数包括登录和心跳。云模式禁用 LINK、LOGIN_OK 和 ACK 台架命令，关闭控制端不会注销云会话。其余传感器注入操作仅供受信同 UID 台架使用。部署时应使用专用低权限账号，隔离调试接口。

[集成测试](../../tests/integration/test_cloud.py) 在 GitHub Actions 临时环境生成证书并启动回环 HTTPS 服务与 Mosquitto。测试不连接车厂平台，未验证运营商网络、车厂 PKI、实际证书轮换及长时间离线容量。
