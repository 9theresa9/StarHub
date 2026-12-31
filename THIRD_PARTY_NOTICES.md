# StarHub 第三方组件与许可说明

StarHub 自有代码和文档采用 [MIT 许可证](LICENSE)。第三方组件保留各自的版权和许可条款。下表按目标和用途列出直接依赖、可选系统服务与主要验证工具。软件包可能包含按其他条款授权的文件，分发时应按实际版本、文件和链接方式核对原始声明。此清单不覆盖所有传递依赖。

## 核对依据

- [顶层构建清单](CMakeLists.txt)定义依赖查找和功能开关，[模块清单](Project/CMakeLists.txt)定义各目标的源文件与链接关系。下表中的源码链接指向实际调用位置。
- [Linux NCU](.github/workflows/linux.yml) 的 [quality 任务](https://github.com/9theresa9/StarHub/actions/runs/53018623080/job/164165993858)通过 [check-dependencies.py](tools/check-dependencies.py) 将七个 Ubuntu 包的版本和版权声明保存为 `quality` 产物中的 `packages.tsv` 和 `licenses/<包名>.txt`。第一张表采用提交 `d3bd4b0` 的记录。表中版本是该次 CI 的快照。
- 其余已标明的许可来自 Ubuntu 系统包的 `/usr/share/doc/<包名>/copyright` 或随包提供的头文件声明。表中列出主许可及相关例外。只查到组件名、版本或安装命令时标为“需核实”。

## C++ 运行库与链接依赖

`gateway_core` 和 `gateway_sample` 使用 C++ 运行库与 Linux 系统接口。仅构建这两个目标时无需以下产品开发库。独立以太网目标也需要 libsodium。完整产品 `tbox` 默认启用三种可选传输。

| 组件与 Ubuntu 包 | 本次 CI 版本 | 使用范围 | 许可 |
|---|---|---|---|
| GNU libstdc++ · `libstdc++6` | `14.2.0-4ubuntu2~24.04.1` | C++20 标准库与运行时 | GPL-3.0-or-later，附 GCC Runtime Library Exception 3.1 |
| libsodium · `libsodium-dev` | `1.0.18-1ubuntu0.24.04.1` | [Csm](Project/BSW/Security/csm.cpp) 的快照保护和验签、[SecOC](Project/BSW/Security/secoc.cpp) 的消息认证 | ISC，部分文件另有声明 |
| zlib · `zlib1g-dev` | `1:1.3.dfsg-3.1ubuntu2.3` | [事件片段 gzip](Project/Platform/Linux/recorder/incident.cpp)、[路由快照 CRC](Project/Platform/Linux/storage/route_store.cpp) | Zlib |
| libsystemd · `libsystemd-dev` | `255.4-1ubuntu8.19` | [就绪和看门狗通知](Project/Platform/Linux/os/supervision.cpp)、sd-bus 通信 | LGPL-2.1-or-later，部分文件另有声明 |
| OpenSSL · `libssl-dev` | `3.0.13-0ubuntu3.18` | 完整产品链接 libssl 与 libcrypto，用于[身份校验](Project/Platform/Linux/cloud/identity.cpp)和[随机数](Project/Platform/Linux/communication/client.cpp) | Apache-2.0 |
| libcurl · `libcurl4-openssl-dev` | `8.5.0-2ubuntu10.18` | `NCU_WITH_HTTPS` 启用时构建 [HTTPS 适配器](Project/Platform/Linux/cloud/https.cpp)，要求 libcurl 7.85 或更高 | curl |
| libmosquitto · `libmosquitto-dev` | `2.0.18-1build3` | `NCU_WITH_MQTTS` 启用时构建 [MQTTS 适配器](Project/Platform/Linux/cloud/mqtt.cpp) | EPL-2.0 或 EDL-1.0 |

## 系统接口与可选服务

| 组件 | 使用方式 | 系统包许可依据 |
|---|---|---|
| GNU C Library 与 POSIX 线程 | Linux 用户态系统调用封装，CMake 通过 `Threads::Threads` 提供线程支持 | `libc6` 主许可为 LGPL-2.1-or-later |
| Linux 内核、用户态接口与驱动 | [事件循环](Project/Platform/Linux/os/reactor.cpp)、[SocketCAN](Project/Platform/Linux/can/socketcan.cpp)、[ISO-TP](Project/Platform/Linux/can/cantp.cpp)、VLAN、PTP、[GPIO、SPI、I²C](Project/Platform/Linux/device/input.cpp) | `linux-libc-dev` 的内核声明为 GPL-2.0-only。用户态头文件按各自 SPDX 声明核对，例如 `linux/can.h` 为 GPL-2.0-only WITH Linux-syscall-note 或 BSD-3-Clause |
| D-Bus | 通过 libsystemd 的 sd-bus 访问系统服务，CI 使用隔离会话 | `dbus-daemon` 包注明多数代码为 GPL-2.0-or-later 或 AFL-2.1，部分工具及文件另有条款 |
| BlueZ | `NCU_WITH_BLE` 启用时构建 [GATT](Project/Platform/Linux/ble/gatt.cpp) 和[电量采集](Project/Platform/Linux/ble/bluez.cpp)适配器。实体设备通过 D-Bus 访问 `org.bluez` | 需核实实际部署包 |
| NetworkManager、ModemManager | [蜂窝适配器](Project/Platform/Linux/modem/manager.cpp)通过 D-Bus 访问两个服务 | NetworkManager 需核实。`modemmanager` 包主许可为 GPL-2.0-or-later |

## 构建、测试与离线工具

下列工具用于工作流或配套脚本。程序压缩包只包含 `gateway_core`、`gateway_sample`、`tbox` 和 `REVISION`。服务器本地可使用相应工具构建、检查和测试。正式 CI 验收由 GitHub Actions 的 [Linux NCU](.github/workflows/linux.yml) 执行。

| 组件 | 用途 | 许可或核实状态 |
|---|---|---|
| CMake 3.20+、CTest、Ninja | 构建配置、测试和生成构建规则 | `cmake` 包主许可为 BSD-3-Clause。Ninja 需核实 |
| GNU 工具链、Binutils、ASan、UBSan | CI 的 C++ 工具链、`readelf` 依赖检查、运行时检测 | GCC 与 `binutils` 主许可为 GPL-3.0-or-later。检测运行库见 `libasan8`、`libubsan1` 版权文件中 libsanitizer 的 LLVM 贡献者许可条款，标准标识需核实 |
| Git、GitHub Actions | 获取源码、父提交比较、上传产物 | `git` 主许可为 GPL-2.0-only。`actions/checkout` 和 `actions/upload-artifact` 的固定版本许可需核实 |
| APT、dpkg | 工作流安装软件包，依赖清单脚本通过 `dpkg-query` 查询版本 | `apt`、`dpkg` 主许可均为 GPL-2.0-or-later |
| Bash、GNU Coreutils、grep、diffutils、tar、gzip | 工作流命令、差异比对、打包和 SHA-256 校验 | Ubuntu 对应包主许可均为 GPL-3.0-or-later |
| Cppcheck、Valgrind（Helgrind） | 静态分析、队列并发检查 | 两者均需核实 |
| Mosquitto、Mosquitto clients、OpenSSL 命令行 | [回环代理、客户端与临时测试证书](tests/integration/test_cloud.py) | Mosquitto 源包主许可为 EPL-2.0 或 EDL-1.0，见上表。`openssl` 为 Apache-2.0 |
| iproute2、kmod、util-linux、sudo、linuxptp | [虚拟 CAN](tools/test-vcan.sh) 与[隔离以太网](tools/test-ethernet.sh)，涉及 vcan、can-isotp、8021q、veth、`ptp4l` 和 [`pmc`](tools/gptp-status.sh) | `iproute2` 为 GPL-2.0-only。`kmod` 工具为 GPL-2.0-or-later。`util-linux` 主许可为 GPL-2.0-or-later，`nsenter` 为 GPL-2.0-only。`sudo` 主许可为 ISC。linuxptp 需核实 |
| Python 3、venv、pip | 测试、配置生成、质量工具环境 | `python3.12` 含 PSF License Version 2 及各文件声明。`python3-pip` 主许可为 Expat |
| `cantools==40.2.1`、`gcovr==8.3`、`dbus-next==0.2.3`、`PyNaCl==1.6.2` | [DBC 转换](tools/import_dbc.py)、覆盖率、[模拟 BlueZ](tests/integration/test_bluez.py) | 四项均需核实 |
| `python-can[mf4]==4.7.0`、`asammdf==8.8.35`、`paramiko==4.0.0` | [记录仪工具依赖](tools/recording-requirements.txt)，用于[格式转换](tools/can_logs.py)和 [SFTP 下载](tools/fetch_recording.py) | 三项均需核实 |
| tree-sitter、tree-sitter-cpp | 可选的[离线源码统计](tools/source_metrics.py)，不参与产品链接 | 两项均需核实 |

CI 的 `python-tools.json` 记录安装版本。它和包名清单都不能替代对应发行版的许可原文。更新依赖时请同步核对工作流、实际产物和各包的版权声明。
