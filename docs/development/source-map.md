---
id: development.source-map
type: reference
audience: maintainer
source_language: zh_CN
---

(development.source-map)=
# 当前源码与维护边界

本页定位当前实现。生产 MCU 包包含 STM32F1、STM32F4、GD32F403 和 GD32F4xx，精确器件与模式以
[支持范围](../reference/platforms/support.md)为准。板卡与软件参考分别声明装配。
其他 SDK 原位保留，执行记录与物理资格单独维护。

```text
core/
arch/arm/cortex_m/
arch/native/
io/
soc/stm32/stm32f4/
  package.json
  facts/
  system/
  drivers/<domain>/
  drivers/ip/
  private/
  sdk/
soc/stm32/stm32f1/
soc/gd32/{common,gd32f403,gd32f4xx}/
boards/
components/{algorithms,control,runtime,buses,devices,services,protocols,ui}/
os/{baremetal,freertos,threadx,native}/
cmake/{platform,presets,toolchains,package}/
tools/{configure,dev,documentation,evidence,hil,maintenance,measurement,testing}/
scripts/{ci,setup,tools,validation}/
tests/{behavior,integration,support,cmake}/
docs/{tutorials,guides,explanation,reference,development}/
dependencies/
ext/
vendors/
.github/
.vscode/
```

| 维护问题 | 权威入口 |
|---|---|
| 请求、deadline 与借用 | [Core](../../core/README.md) |
| CPU 原语与上下文 | [Arch](../../arch/README.md) |
| 公共 face、ops 与通用机制 | [I/O](../../io/README.md) |
| F4 启动、时钟和外设实现 | [F4 支持包](../../soc/stm32/stm32f4/README.md) |
| GD32 的独立启动、器件事实与勘误边界 | [GD32F403](../../soc/gd32/gd32f403/README.md)、[GD32F4xx](../../soc/gd32/gd32f4xx/README.md) |
| PCB 接线与电气条件 | [Board](../../boards/README.md) |
| 等待、任务和内核责任 | [OS](../../os/README.md) |
| 外部器件与可选机制 | [组件](../../components/README.md) |
| 包、binding 与接入边界 | [接入指南](../guides/provider-porting.md)、[package loader](../../tools/configure/packages.py) |
| 资料身份与已审适用范围 | 包内 `facts/review_profiles.json`、[ProfileSet](../../tools/configure/reference_profiles.py) |
| 领域与私有值 | [DomainPolicies](../../tools/configure/domain_policies.py)、[IR](../../tools/configure/ir.py) |
| 静态对象与 IRQ／endpoint 连接 | [StaticRecipe／StaticObjects](../../tools/configure/generation/static_recipe.py)、[SharedIrq](../../tools/configure/generation/shared_irq.py)、[ChildGroups](../../tools/configure/generation/static_endpoints.py) |
| 单层声明和值片段 | [StaticFragments](../../tools/configure/generation/static_fragments.py) |
| 配置与构建 | [工具](../../tools/README.md)、[CMake](../../cmake/README.md) |
| 模型、链接与执行证据 | [测试](../../tests/README.md)、[交付边界](../reference/platforms/index.md) |

顶层共享 MCU `drivers/` 已归入 F4，不增加运行时转发。ILI9341、XPT2046、W25
继续通过公共 I/O 访问设备，留在组件目录，不随 MCU 支持包迁移。

Board 和 SoC 不加载本地 Python 插件。声明式包由通用 DataProvider 读取同一快照的
事实和显式 binding 文件，DomainPolicies 决定已维护公共语义与私有投影，有限静态
节点生成配置、存储、face、IRQ 与固定生命周期连接。CMake 仍拥有唯一 C 源码图，
SDK 只按选择的包导出归属收集源码。结构图见
[FIG-03 构建期输入与产物](../assets/diagrams/configuration-generation.svg)，
详细字段由[包与绑定合同](../reference/contracts/package-bindings.md)唯一维护，操作步骤见[接入指南](../guides/provider-porting.md)。

生产配置通过通用 DataProvider 读取包事实和静态连接，不加载家族 Python 构造模块。
硬件算法和执行顺序由 C 维护；主机配置代码不进入固件。完整装配分别接受资源校验、
生成模型、ARM链接和独立SDK消费检查。

Core `private/platform_lifecycle_impl.h` 维护整平台启动、停止、回滚与诊断，F4
`system/stm32f4_platform_lifecycle_impl.h` 维护 System 与共享资源的 C 协调；各自的
`.c` 公共入口复用同一实现，固定装配让编译器看到常量并裁剪分支。主机只维护
一套配置实现，其代码不进入 MCU 镜像。实际生成 factory、模型与 ARM 产物
各自验证，不能把源码移动视为整条链路已经验收。
Native 必须显式启用测试 scope，不进入生产系列目录或能力聚合表。


## 目录维护规则

公共头位于所属模块的 `include/nexus/`，实现与内部合同分别放在 `src/` 和
`private/`；只在实际规模需要时增加子目录，不要求每个叶子拥有相同空层级。
新组件加入相应职责分类并显式登记 CMake；新增同类器件优先维护精确事实和复用 C。
新增公共语义仍需同时审查接口、配置和验证，不假设任意硬件都能只填数据。

`tools/` 维护可复用的主机能力，`scripts/` 提供安装和工程门禁入口，`.github/`
编排相同工具，`.vscode/` 只引用受维护 preset。测试按被测领域组织，源码合同、
独立 SDK 消费和物理观测各保留自己的准入；删除夹具须说明合同退役或独立替代证据。

`dependencies/` 记录锁定身份和审核，`ext/` 保存通用依赖，`vendors/` 保存官方
硬件依赖与未启用库存。供应方原目录和许可证不按 Nexus 风格重排。`.git/`、
`.venv/` 与 `build/` 是本地状态；清理构建产物前保留仍需追溯的唯一原始记录。

## 按改动选择验证

| 改动 | 维护证据 |
| --- | --- |
| 作者字段、包或绑定 | 真实解析/拒绝用例、不可变IR和确定性生成 |
| CPU原语与ABI | 指令/模型门禁、精确CPU Runtime编译 |
| 请求、IRQ、DMA与停止 | 生产C故障回归、借用/取消/排空与实例隔离 |
| PCB和系统事实 | 资料审核、资源冲突负例、精确ARM ELF；物理行为另做HIL |
| CMake与导出 | 真实外部项目配置、链接、搬移和独立SDK消费 |
| 文档 | 内容/图示语义审查、全量链接/消息与严格双语验证 |

验证入口见[开发工作流](workflow.md)；资格范围由[验证边界](../reference/platforms/qualification.md)定义。文档定位表不形成第二份测试计划或构建图。
