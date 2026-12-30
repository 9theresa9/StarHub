# Gateway Demo · Linux NCU

面向 Linux 离线台架的 T-Box 与单向 CAN 网关。产品代码统一使用 C++20，应用服务、手写 RTE 和基础软件按 AUTOSAR Classic 职责分层。构建和运行独立于原嵌入式工程，使用合成车型数据。

## 编译和验证

需要 Linux、C++20 编译器、CMake 3.20 以上、GNU Make 或 Ninja、libsodium、libsystemd。测试需要 Python 3 和支持 Ed25519 的 OpenSSL 命令行。下面使用默认 CMake 生成器。

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build --parallel 3
ctest --test-dir build --output-on-failure
./build/gateway < tests/fixtures/tbox.in
./build/tbox < tests/fixtures/diagnostics.in
```

也可以用 `make -j3 test` 完成配置、编译和测试。运行 `make -j3 sanitize` 在独立目录执行 ASan 和 UBSan 检查。两个可执行入口使用同一程序。

虚拟 CAN 与多帧诊断测试可执行 `make -j3 test-vcan-isolated`，需要 sudo 和内核模块。参见[运行监控及恢复说明](docs/interfaces/supervision.md)。仓库的 [GitHub Actions](.github/workflows/linux.yml) 对 main 推送及拉取请求分别执行常规构建、内存检查和虚拟总线测试。

## 本地服务

在一个终端运行 `make service`，另一个终端执行

```sh
python3 tools/bench.py < tests/fixtures/tbox.in
```

[评审入口](docs/README.md) · [C++ 工程分层](docs/architecture/project-layout.md) · [总体架构](docs/architecture/ncu-framework.md) · [厂商与 CP 对照](docs/architecture/industry-alignment.md) · [诊断示例](docs/interfaces/diagnostics.md) · [运行与密钥配置](docs/interfaces/host.md) · [验证范围](docs/verification/review.md)
