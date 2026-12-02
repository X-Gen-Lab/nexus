# SoC 系列支持包

当前提供 [STM32F4](stm32/stm32f4/README.md)、[STM32F1](stm32/stm32f1/README.md)、
[GD32F4xx](gd32/gd32f4xx/README.md) 和 [GD32F403](gd32/gd32f403/README.md)。
F4 覆盖四个 F407 Board 及其他软件参考。F1 提供 NUCLEO-F103RB 与 F100／101／102／103／105／107 的精确软件参考。
GD32F405／407／425／427／450／470 共用一套厂商库，GD32F403 独立选择 RCU、GPIO、DMA 和启动代码。
各包分别声明接线和模式。事实、源码、
ARM 链接与物理资格分开，不能由系列目录名或 SDK 宏推定全部支持。

SoC 拥有启动、时钟、内存、IRQ／DMA、资源收条和控制器私有状态；公共产品接口使用
Nexus 类型，官方 HAL／LL、Handle 与 Device 类型保持私有。系列包以 `facts/` 保存
事实，`system/` 保存启动与系统机制，`drivers/<domain>/` 就近维护 binding、实例
布局和 C 实现，`sdk/` 选择官方库。跨域共享实现留在包内，不增加运行时转发。

芯片与路线数据由 JSON 维护，PCB 接线由 [Board](../boards/README.md) 声明。配置工具
集中在 `tools/configure/`；本目录不包含 Python 生成插件。硬件算法和生命周期由
手写 C 维护，主机工具负责静态装配。接入重构目标与实际任务状态见
[当前架构](../docs/explanation/platform-architecture.md)。

`vendors/` 原位保留全部来源，只有当前选择的依赖进入构建。Native 模型已迁入
[测试支撑](../tests/support/native/README.md)，必须显式启用测试 scope。

新增器件先维护精确型号、器件宏、封装、存储、启动与资源路线，再复用已验证硬件
profile；新增硬件行为写 C 和合同测试。配置成功、ARM 链接和物理 HIL 各自提供证据，
不互相替代。当前 HIL 为 `not_executed`，详见[支持范围](../docs/reference/platforms/support.md)。
