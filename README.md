# Nexus 嵌入式基础与实时控制平台

Nexus 面向机器人、工业控制和智能硬件，为资源受限的 MCU 提供 C11 接口、静态装配和显式的资源管理。产品选择硬件、执行方式和组件，保留自己的任务、调度、分区和恢复策略。

[在线文档](https://x-gen-lab.github.io/nexus/) · [源码文档](docs/index.md) · [架构候选与迁移](docs/development/roadmap.md) · [公共示例](https://github.com/X-Gen-Lab/nexus-examples)

本页相对链接按完整源码检出编写。使用已安装 SDK 时，请按 SDK manifest 中的
source commit 检出同版本的 `X-Gen-Lab/nexus`，从该检出阅读文档与测试。

## 选择接入路径

| 想完成的任务 | 从这里开始 | 需要准备 |
| --- | --- | --- |
| 在已有 C 工程中计算 CRC | [独立计算 CRC](docs/guides/cmake-consumption.md)，只链接 `Nexus::AlgorithmsCRC` | 固定版本源码、C11 编译器和 CMake。无需 Python、板卡、子模块或装配文件 |
| 试用电机与轴控制 | 从[独立 Clarke 变换](docs/guides/control-and-smart-devices.md)开始，按需组合[电流环、轴与电驱](docs/explanation/motor-control.md) | 可选 Tier 2 候选。纯计算无需板卡，F407 软件参考的硬件时序与实板资格待验证 |
| 从板卡生成 MCU 固件 | [首次 F407 构建](docs/tutorials/first-f407.md)，或使用下方预设 | 按[支持范围](docs/reference/platforms/support.md)选料号、板卡和模式，准备所选依赖和交叉工具链 |
| 在现有厂商 SDK 中复用代码 | 保留原生启动、驱动和调度，按需引入[独立组件](docs/guides/cmake-consumption.md)。需要统一端口时再评估 [ESP-IDF 托管接入](docs/guides/esp-idf.md) | 沿用产品工具链。使用[可搬移源码包](docs/guides/use-source-sdk.md)时另需配套校验工具 |

## 用预设构建启明板固件

按[源码指南](docs/guides/source-checkout.md)准备没有未提交改动的检出，准备 ARM 工具链、CMake 和 Ninja。在已安装 setuptools 77 及以上版本和 wheel 的 Python 3.11+ 虚拟环境中，从检出根目录构建启明板裸机固件。只有显式准备依赖时允许联网。

```sh
python -m pip install --no-index --no-deps --no-build-isolation .
nx prepare --checkout . --preset stm32-qiming-baremetal --allow-network
nx configure --checkout . --preset stm32-qiming-baremetal
nx build --checkout . --preset stm32-qiming-baremetal
```

在 `build/stm32-qiming-baremetal/bin` 核对 ELF、BIN 和 map。只有主机时，按[首次 Native 运行](docs/tutorials/first-native.md)执行软件合同。

## 从装配到应用

| 边界 | 在哪里做决定 |
| --- | --- |
| [Assembly](docs/guides/app-configuration.md) | 产品 TOML 选择能力，芯片和板卡事实约束路由与资源，构建前拒绝冲突。 |
| [Platform](docs/explanation/platform-architecture.md) | 自主管理平台负责启动与硬件资源，托管平台只管理自己取得的资源。 |
| [I/O](io/README.md) | 同步调用直接返回，异步操作按硬件完成条件结束借用。 |
| [Core](core/README.md) | 共享结果、单调时间、请求和可撤销资源的合同。 |
| [Application](docs/explanation/ownership.md) | 取得静态接口，提供存储与执行者，推进请求并在停机前排空。 |

按[支持范围](docs/reference/platforms/support.md)核对料号、板卡、模式和后端。软件模型、链接和独立消费的证据各有[适用范围](docs/reference/platforms/qualification.md)。实板 HIL 为 `not_executed`，正式发行以 [GitHub Releases](https://github.com/X-Gen-Lab/nexus/releases) 为准。

要确认实际编译的能力或排查重复编译，按[排错指南](docs/guides/troubleshooting.md)检查 Ninja 日志。扩展平台时，按[源码地图](docs/development/source-map.md)定位职责，依照 [Board](docs/guides/board-porting.md)、[Provider](docs/guides/provider-porting.md) 或[组件](docs/guides/component-porting.md)指南接入，再按[开发流程](docs/development/workflow.md)和[工程合同](docs/reference/contracts/engineering.md)验证。
