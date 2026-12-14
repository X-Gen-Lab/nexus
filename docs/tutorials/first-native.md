---
id: tutorials.first-native
type: tutorial
audience: consumer
source_language: zh_CN
---

# 运行第一个 Native 应用

在 Linux 上用 Bash、Python 3.11+、CMake 3.31+、Ninja 和主机 C/C++ 编译器运行一个 GPIO 与 UART 应用。按[源码指南](../guides/source-checkout.md)取得 Nexus。此装配只用仓内源码，Native 模型不会访问主机串口。

## 创建独立工程

从检出根复制[应用](../../tests/integration/robot/CMakeLists.txt)所需的文件。`power.c` 接受 11 至 15 的字节值，`node.c` 负责回复和停止，`scenario.c` 向模型注入事件与故障。

```sh
NEXUS_SOURCE="$PWD"
PRODUCT_DIR="$(mktemp -d)"
cp tests/integration/robot/{CMakeLists.txt,node.h,node.c,power.c,scenario.c,native.toml} "$PRODUCT_DIR"
cmake -S "$PRODUCT_DIR" -B "$PRODUCT_DIR/build" -G Ninja \
  -DNexus_DIR="$NEXUS_SOURCE/cmake" -DNEXUS_TEST_SUPPORT=ON \
  -DNEXUS_ASSEMBLY_FILE="$PRODUCT_DIR/native.toml" -DROBOT_NODE=power
cmake --build "$PRODUCT_DIR/build" --parallel 2
"$PRODUCT_DIR/build/bin/power" 12 10
```

## 核对结果

第一个参数应被接受，第二个应被拒绝。程序验证正常结清、启动失败、超时和取消，成功时输出以下四行并返回零。若出现 `Scenario failed at line`，检查 `scenario.c` 对应行的条件和输入顺序。

```text
rejected admitted serviced settled
start-failure settled recovered
timeout drain quarantine recovered re-admitted
stop closing cancelled joined
```

保留 `PRODUCT_DIR`，继续[跟踪请求借用](async-io.md)。要用同一份应用逻辑构建 MCU 镜像，见[首次 F407 构建](first-f407.md)。
