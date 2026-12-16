---
id: development.source-map
type: reference
audience: maintainer
source_language: zh_CN
---

(development.source-map)=
# 当前源码与维护边界

按需要修改的行为定位实现。先查[精确支持范围](../reference/platforms/support.md)，再核对所属目录的硬件和编译约束。

| 维护问题 | 权威入口 |
|---|---|
| 请求、deadline 与借用 | [Core](../../core/README.md) |
| CPU 原语与上下文 | [Arch](../../arch/README.md) |
| 公共 face、ops 与通用机制 | [I/O](../../io/README.md) |
| STM32 启动、时钟和外设实现 | [F1](../../soc/stm32/stm32f1/README.md)、[F4](../../soc/stm32/stm32f4/README.md) |
| 托管平台资源与 SDK 边界 | [Espressif](../../soc/espressif/README.md)、[Hosted](../../platform/hosted/README.md) |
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

`platform/private/platform_lifecycle_impl.h` 负责整平台启动、停止、回滚和诊断。F4 的 `system/stm32f4_platform_lifecycle_impl.h` 协调 System 和共享资源。生成器只连接静态入口，硬件顺序由 C 实现。配置数据和挂接方式见[包与绑定合同](../reference/contracts/package-bindings.md)。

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
