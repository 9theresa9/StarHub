# Gateway Demo · Linux NCU

Linux C++20 T-Box 与单向 CAN 网关。支持[车载以太网台架](docs/interfaces/ethernet.md)上的 VLAN、SOME/IP-SD、认证快照和 DoIP 只读诊断，附 linuxptp 同步观测配置。应用服务、手写 RTE 和基础软件按 AUTOSAR Classic 职责分层。默认使用合成车型和离线回放。[统一通信接口](docs/interfaces/communication.md)支持 HTTPS、MQTTS 和 BLE GATT，支持[证书到期监测与在线换证](docs/interfaces/cloud.md#在线换证)。

## GitHub 编译与下载

项目统一在 **GitHub Actions** 上编译。推送 main、提交拉取请求或手动触发 [Linux NCU](https://github.com/9theresa9/gateway-demo/actions/workflows/linux.yml) 后，选择目标提交的运行记录，检查 host、sanitizers、vcan 和 quality 四项结果。Artifacts 提供 JUnit、覆盖率、依赖清单和 Linux x86_64 程序包。保留期为 14 天。

宿主机使用 Ubuntu 24.04，程序动态链接 libsodium、libsystemd、libcurl、libmosquitto、zlib 和 OpenSSL。以下命令在仓库根目录执行，使用已登录且能访问仓库的 GitHub CLI 下载指定运行的产物。将 RUN_ID 设为页面上的运行编号，使用空的 dist 目录。

```sh
SHA=$(gh run view "$RUN_ID" --json headSha --jq .headSha)
gh run download "$RUN_ID" --name "ncu-linux-x86_64-$SHA" --dir dist
(cd dist && sha256sum -c SHA256SUMS && tar -xzf ncu-linux-x86_64.tar.gz && test "$(cat REVISION)" = "$SHA")
./dist/gateway < tests/fixtures/tbox.in
./dist/tbox < tests/fixtures/diagnostics.in
```

校验文件可检测下载损坏。REVISION 记录对应提交，程序包未签名。两个入口使用同一程序。

## 整车 CAN 记录仪

[记录仪](docs/interfaces/recorder.md)独立于 DBC 及转发白名单，可见的 SocketCAN 总线均参与采集。默认关闭。以下命令开启全量归档，需监测独立存储的可用空间。

```sh
install -d -m 700 "$HOME/ncu-can"
NCU_BACKEND=service NCU_RECORD_DIR="$HOME/ncu-can" NCU_RECORD_FILES=0 ./dist/tbox
```

在另一终端运行 `printf 'RECORDER\n' | python3 tools/bench.py` 查看落盘和丢帧计数。详情见 [DBC 导入](docs/interfaces/vehicle-profile.md#导入车型-dbc)及[电源与蜂窝管理](docs/interfaces/power-cellular.md)。

设置 `NCU_EVENTS=1` 启用[事件片段、压缩及导出](docs/interfaces/recorder.md#事件片段)。支持手动标记、碰撞和 SOS，离线工具支持 ASC、BLF、MDF4 和 SFTP 下载。

## 统一通信

启动时通过 `NCU_TRANSPORT=https`、`mqtts` 或 `ble` 选择通道。登录、心跳、上报、业务回执和补传共用一套逻辑。用 `COMM` 查看通信统计，`STATUS` 查看会话与队列。详见[统一接口与通道切换](docs/interfaces/communication.md)、[TLS 配置](docs/interfaces/cloud.md)及[BLE 对端约定](docs/interfaces/ble.md)。

可选[统一下行业务](docs/interfaces/commands.md)支持查询、上报周期设置、OTA 状态机和台架模拟寻车。默认关闭。三种传输使用同一套命令与权限配置。

## BLE 传感器

[BLE 接口](docs/interfaces/ble.md)支持通过 BlueZ 读取已配对设备的电量。以下回放无需蓝牙硬件。

```sh
printf 'PERIPHERAL SAMPLE 12\nPERIPHERAL\nTICK 15000\nPERIPHERAL\n' | NCU_BLE=virtual ./dist/tbox
```

## 运行本机服务

在一个终端运行 `NCU_BACKEND=service ./dist/tbox`，另一个终端执行

```sh
python3 tools/bench.py < tests/fixtures/tbox.in
```

该示例只用于离线台架。启用实际传输后由选定对端提供登录和业务回执，本机控制端无法注入确认。

[评审入口](docs/README.md) · [C++ 工程分层](docs/architecture/project-layout.md) · [总体架构](docs/architecture/ncu-framework.md) · [厂商与 CP 对照](docs/architecture/industry-alignment.md) · [诊断](docs/interfaces/diagnostics.md) · [运行配置](docs/interfaces/host.md) · [监控与恢复](docs/interfaces/supervision.md) · [验证范围](docs/verification/review.md)
