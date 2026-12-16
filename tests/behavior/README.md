# GoogleTest／GoogleMock 行为合同

测试编译真实Core／Arch／I/O／OS／provider／组件算法，只mock外部硬件、kernel边界
或依赖端口。不要用一份测试内重新实现的状态机证明另一份实现正确。

目录按被测责任分为 `core/`、`arch/`、`platform/`、`io/`、`os/`、`soc/` 和
`components/`；共享模型位于相邻的 `../support/`。根 CMake 统一注册 CTest，
各领域 `.cmake` 就近列出源码与私有依赖，不建立第二套测试注册机制。

行为测试只链接实际调用的 I/O 域。只用声明的模型链接 `Nexus::IOContract`，
附加适配器由调用方显式链接。Cortex-M 基础 IRQ 模型按指令集宏、优先级掩码与
DWT 能力区分编译上下文。M0 和 M0+、M4 和 M7、M55 和 M85 分别共用相同输入的
主机断言。真实 ARM 编译、ABI 和扩展能力仍按各 CPU 单独验证。

`.cmake`文件注册维护目标；`*_test.cpp`观察公共行为，`*_model.h`与配套port建立
明确硬件边界。独立实例、拒绝无效果、取消、deadline、QUARANTINED、真实排空与
最后SETTLED访问是主要合同。模型不能证明实物IRQ延迟／DMA吞吐／电气。

先准备锁定 `ext/googletest`，再从仓库根执行普通完整门禁：

```sh
python scripts/ci/tdd_gate.py --all --preset native-debug
```

hook 与 Native CI 执行同一完整 CTest 计划，并核对实际 GoogleTest 用例身份。
实际发现的每个Google用例必须无filter／shard执行并产生fresh XML，缺失、跳过、
额外／陈旧报告、失败均拒绝。Debug／Release／sanitizer结果各自记录，不跨模式继承。
C++17与框架只用于host；MCU不链接测试runtime。

TLS peer fixture中的测试凭据及说明有独立来源，不能作为产品信任根；历史证据
保留原source身份。更多工程前提见[测试工具](../../tools/testing/README.md)。
