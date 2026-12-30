# Linux 原生版本验证记录

项目在 GitHub Actions 的 Ubuntu 24.04 环境中编译和验证。常规及 ASan/UBSan 两组使用相同的 CTest 套件，另有独立 vcan 任务。按[下载说明](../../README.md#github-编译与下载)核对运行编号、程序包摘要和提交号。

[云端集成测试](../../tests/integration/test_cloud.py) 使用临时 CA、独立设备证书、回环 HTTPS 服务和 Mosquitto。覆盖身份错配、权限拒绝、登录及心跳、HTTPS 证书名称不匹配、错序和过期 ACK、坐标开关、加密补传及 MQTT 应用回执。云通信第一轮的[工作流记录](https://github.com/9theresa9/gateway-demo/actions/runs/52695306027)包含三项检查。后续结果以目标提交的运行记录为准。

## 证书生命周期验收

在 GitHub 的 cloud 套件中，HTTPS 测试记录对端实际收到的证书序列号，检查半套文件、SIGHUP、自动检查、平台拒绝候选登录及旧身份恢复。短期证书自然到期后应暂停上报，成功替换后补发积压数据。MQTTS 使用独立 Broker 验证换证后的再次登录及身份代次。验收仅涉及临时 CA 和合成数据。

## 早期本地验证记录

以下为 2026-12-30 的开发记录，保留当时的构建命令用于追溯。后续编译统一在 GitHub 完成。

| 检查 | 结果与覆盖 |
|---|---|
| `./build/gateway < /dev/null` | 完整 C++ 程序退出 0，启动行含换行前的空格，字节比较通过 |
| CMake 空目录构建 | 将待提交文件导出到独立目录，CC 指向不存在的路径。初次 C++ 迁移时的 33 个编译单元均使用 C++20，四组 CTest 全部通过 |
| `make check-layers` | 六层头文件依赖、应用服务边界和同名入口检查通过 |
| `make -j3 test` | 字段解码测试通过，18 组黑盒回放及 28 组 Linux 集成测试通过 |
| `make -s analyze` | 直接依赖检查与 C++ 严格警告语法检查通过 |
| `make -j3 sanitize` | 同一测试集在 ASan、UBSan 下通过 |
| `make service` 与台架客户端 | 两个本地进程，17 条指令均返回 OK，SIGTERM 退出 0 |
| `tools/test-vcan.sh` | 隔离网络命名空间内通过白名单、ISO-TP 多帧收发、会话隔离、A/B 两端 Bus-Off 及恢复测试 |

[黑盒回放](../../tests/integration/test_replay.py) 检查路由结果、过期、队列满载、断线和重试、GPS、围栏、里程、逻辑休眠、SOS、模拟 OTA、持久化与错误输入。

[Linux 集成测试](../../tests/integration/test_native.py) 启动真实子进程，验证空输入启动、后端配置错误、密钥长度、显式空验签参数禁止模拟成功、单调时钟触发 3 秒重试、重启后解密补发、文件独占、密钥权限、错密钥和篡改拒绝、NMEA、充电超时、供电中断升级、缺失验签参数和修改包拒绝。验签使用本地临时生成的测试密钥。没有接触真实密钥、云端、车辆或紧急号码。

[新增路由和诊断验证](../architecture/industry-alignment.md) 覆盖独立关组、休眠与唤醒、策略阻止期间保持发送故障、按状态筛选、抑制正响应、重复故障与恢复、冻结帧、加密重启和旧队列升级。连续触发并恢复 260 次发送故障后，扩展记录为 FF。读取重复 DTC 或计数为 256 的存档时，进程拒绝启动并保留原文件。

[监控和恢复测试](../interfaces/supervision.md) 通过 SIGSTOP/SIGCONT 验证周期超限、恢复和本机看门狗通知。已验证日志轮转、符号链接拒绝、队列快照恢复、待提交数据截断、进度倒退和非法诊断块。虚拟总线故障使用合成错误帧，不能代表物理控制器恢复。GitHub Actions 的各次结果以[工作流](../../.github/workflows/linux.yml)执行记录为准。

## 台架复现

```sh
./dist/tbox < tests/fixtures/tbox.in
```

常驻服务另开终端运行 `python3 tools/bench.py < tests/fixtures/tbox.in`。两种模式都观察到 3 帧转发，6 条记录全部获得 ACK，剩余队列为 0，速度 513、SOC 80、充电状态 2、定位有效。该场景中的 ACK 由台架提供。

运行 `./dist/tbox < tests/fixtures/diagnostics.in` 可复现[分组转发与诊断查询](../interfaces/diagnostics.md)。确认 rx=4、tx=2、tx_fail=1、blocked=1、collected=2，故障恢复后 faults=0、history=8，最后一行为 SELFTEST PASS。

## 评审边界

本轮未证明硬实时调度、掉电最后一笔事务、硬件安全、车厂生产云认证与实际车控能力。真实车型及法规符合性需要主机厂输入、需求到测试追溯、工具链检查、目标硬件资源预算、故障注入、HIL 和整车验收。具体缺口见[功能覆盖](../architecture/tbox-scope.md)。
