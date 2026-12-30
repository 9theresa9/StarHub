# Gateway Demo · Linux NCU

Linux C++20 T-Box 与单向 CAN 网关。支持[车载以太网台架](docs/interfaces/ethernet.md)上的 VLAN、SOME/IP-SD、认证快照和 DoIP 只读诊断，附 linuxptp 同步观测配置。应用服务、手写 RTE 和基础软件按 AUTOSAR Classic 职责分层。默认使用合成车型和离线回放。可选 [HTTPS 或 MQTT 双向 TLS 通信](docs/interfaces/cloud.md)，支持[证书到期监测与在线换证](docs/interfaces/cloud.md#在线换证)。

## GitHub 编译与下载

项目统一在 **GitHub Actions** 上编译。推送 main、提交拉取请求或手动触发 [Linux NCU](https://github.com/9theresa9/gateway-demo/actions/workflows/linux.yml) 后，选择目标提交的运行记录，检查 host、sanitizers 和 vcan 三项结果。Artifacts 中提供两份 JUnit 报告和 Linux x86_64 程序包。保留期为 14 天。

宿主机使用 Ubuntu 24.04，程序动态链接 libsodium、libsystemd、libcurl、libmosquitto 和 OpenSSL。以下命令在仓库根目录执行，使用已登录且能访问仓库的 GitHub CLI 下载指定运行的产物。将 RUN_ID 设为页面上的运行编号，使用空的 dist 目录。

```sh
SHA=$(gh run view "$RUN_ID" --json headSha --jq .headSha)
gh run download "$RUN_ID" --name "ncu-linux-x86_64-$SHA" --dir dist
(cd dist && sha256sum -c SHA256SUMS && tar -xzf ncu-linux-x86_64.tar.gz && test "$(cat REVISION)" = "$SHA")
./dist/gateway < tests/fixtures/tbox.in
./dist/tbox < tests/fixtures/diagnostics.in
```

校验文件可检测下载损坏。REVISION 记录对应提交，程序包未签名。两个入口使用同一程序。

## 运行本机服务

在一个终端运行 `NCU_BACKEND=service ./dist/tbox`，另一个终端执行

```sh
python3 tools/bench.py < tests/fixtures/tbox.in
```

该示例只用于离线台架。启用云端后由网络端点提供登录和业务回执，本机控制端无法注入确认。

[评审入口](docs/README.md) · [C++ 工程分层](docs/architecture/project-layout.md) · [总体架构](docs/architecture/ncu-framework.md) · [厂商与 CP 对照](docs/architecture/industry-alignment.md) · [诊断](docs/interfaces/diagnostics.md) · [运行配置](docs/interfaces/host.md) · [监控与恢复](docs/interfaces/supervision.md) · [验证范围](docs/verification/review.md)
