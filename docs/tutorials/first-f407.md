---
id: tutorials.first-f407
type: tutorial
audience: consumer
source_language: zh_CN
---

# 构建第一个 STM32F407 镜像

在 Linux 上构建 STM32F407ZGT6 启明核心板的裸机应用。按[源码指南](../guides/source-checkout.md)取得干净检出，准备 Bash、Python 3.11+、CMake 3.31+、Ninja 和带 C/C++ 编译器的锁定 ARM GCC 工具链。

## 准备所选装配

从检出根复制[应用](../../tests/integration/robot/CMakeLists.txt)和[装配](../../tests/integration/robot/f407.toml)。与 [Native 应用](first-native.md)共用 `node.c` 和 `power.c`，用 `run.c` 的主循环处理 UART 事件。只有准备依赖时显式允许联网。

```sh
NEXUS_SOURCE="$PWD"
PRODUCT_DIR="$(mktemp -d)"
cp tests/integration/robot/{CMakeLists.txt,node.h,node.c,power.c,run.c,f407.toml} "$PRODUCT_DIR"
python tools/dev/dev.py prepare --scope assembly \
  --assembly "$PRODUCT_DIR/f407.toml" --allow-network
```

## 编译并检查镜像

```sh
cmake -S "$PRODUCT_DIR" -B "$PRODUCT_DIR/build" -G Ninja \
  -DNexus_DIR="$NEXUS_SOURCE/cmake" \
  -DCMAKE_TOOLCHAIN_FILE="$NEXUS_SOURCE/cmake/toolchains/arm-gcc.cmake" \
  -DNEXUS_ASSEMBLY_FILE="$PRODUCT_DIR/f407.toml" -DROBOT_NODE=power
cmake --build "$PRODUCT_DIR/build" --parallel 2
ls "$PRODUCT_DIR/build/bin"
```

核对 `power.elf`、`power.bin`、`power.map` 和 `power.resources.json`。确认板卡为 `stm32f407zg-qiming-core` 且资源预算通过。准备或编译失败时，先核对[工具与输入](../guides/troubleshooting.md)。镜像和资源报告无法证明板上时钟、串口或电气行为，实板 HIL 为 `not_executed`。
