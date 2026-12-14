# Nexus 平台维护规范

从当前分支的源码、目录 README 和本次差异开始。平台维护者负责最终交付。
一项事实只在所属文档更新，其他入口引用它。

## 1. 按问题选择权威文档

| 要回答的问题 | 权威入口 |
| --- | --- |
| 平台为谁解决什么问题 | [项目愿景](docs/explanation/project-vision.md) |
| 为何采用静态装配、窄接口和显式所有权 | [设计原则](docs/explanation/design-principles.md) |
| 当前系统怎样运行，各层拥有哪些状态 | [平台架构](docs/explanation/platform-architecture.md) |
| 各版本的范围与退出条件 | [版本路线图](docs/development/roadmap.md) |
| 如何分工、开发、独立审查与交接 | [开发流程](docs/development/workflow.md) |
| 实现和注释采用什么风格 | [代码规范](docs/development/coding-standards.md) |
| 哪些测试与质量门禁适用 | [工程合同](docs/reference/contracts/engineering.md) |
| 哪些器件、板卡与模式可选 | [支持范围](docs/reference/platforms/support.md) |
| 模型、ARM、SDK 和实板结果分别证明什么 | [验证资格](docs/reference/platforms/qualification.md) |

## 2. 确定变更边界

- Nexus 维护通用机制。应用任务、协议策略、私有 PCB、产品分区、认证、迁移和恢复策略由外部工程维护。公开示例在 `X-Gen-Lab/nexus-examples`。保护私有输入、凭据与产物。
- 接入 SoC 或 Board 前核对料号、封装、路由、勘误与现有 IP 的完整模式。照[包与绑定合同](docs/reference/contracts/package-bindings.md)划分事实、生成连接与 C 硬件行为。优先评估官方 HAL、LL 或 SPL，记录直接访问寄存器的理由，并核对唯一 transport owner。
- 修改 schema、typed IR、factory 或 CMake 时，对照[接入合同](docs/reference/contracts/integration.md)和[构建合同](docs/reference/contracts/build-system.md)检查拒绝路径、静态实例、依赖与独立 SDK 消费。私有实现不得在 Board 或 SoC 引入 Python、在固件基础路径引入堆、隐式调度或运行时注册。
- 更新第三方代码时按[依赖来源与选版](docs/development/dependencies.md)核验 gitlink、来源锁和许可证。保留指定库存，仅准备选中的依赖。生产 SoC 与显式启用的 Native 测试模型分别验收。

## 3. 准入与停止

先说明真实消费者、未解决的约束和不做的损失。优先删除、复用、组合或交给已有 owner。
新增公共语义须说明现有合同为何不足。按[工程手册](docs/reference/contracts/engineering.md)核对维护等级与复杂度预算。
交付前独立检查能否用更少机制保持相同行为。需求满足、门禁通过且剩余成本有依据时停止，不为指标扩大范围。

- **KISS**。优先直接控制流与显式状态。精简实现时保留硬件顺序、回读、屏障和失败恢复。
- **YAGNI**。只实现当前合同。移除废弃入口时，同步清理实现、配置、测试、打包与文档。
- **DRY**。确认单位、完成条件、故障与勘误一致后共享实现。分别保留独立故障与编译上下文的验证。
- **SOLID**。按状态所有权拆分职责，按实际能力划分接口。替换 provider 必须兑现相同的上下文、借用和失败合同。组件依赖领域端口。新增公共语义时一并修改合同和消费者。
- 评估热路径时比较相同配置及工作负载下的 Flash、每实例 RAM、栈及执行时间。设计取舍与依据写入所属权威正文。

## 4. 实施与审查

- 常规任务由一位执行者闭环。跨域任务由总负责人固定基线、合同、文件归属和构建目录后再并行。公共接口、并发、IRQ／DMA、时钟、生命周期、持久化与恢复的变更须经独立审查。具体职责和证据交接见开发流程。
- 审查[请求与观察者寿命](docs/explanation/ownership.md)时，沿拒绝、借用、IRQ／DMA 撤回、排空失败和恢复逐个核对所有者。覆盖同域 deadline、slot／epoch、屏障、中断掩码和 ISR 优先级等适用条件。
- 新行为和缺陷修复先执行真实 RED，再做最小实现、GREEN 和重构。C 合同用 GoogleTest／GoogleMock，Python 工具用 unittest。并行 TDD 在执行 RED 并保存源码、二进制与失败证据后交接。若草稿早于 RED，如实记录次序。聚焦测试沿用实际 `compile_commands.json` 的编译器、标准、宏和警告。纯文档使用内容与译文验证。
- 使用标准 pre-commit 与 commit-msg。检查整个暂存差异及删除项；保留用户未提交工作。不得绕过 hook、自动暂存修复、缩小规定范围或复用成功报告。`--tools none` 仅用于单独执行 Native。共享构建目录独占，完整验收在冻结后的集成树执行。
- 交接前执行实际改动文件的 `python scripts/ci/style_gate.py <changed-files>` 和对应检查。中英文正文、图与 gettext 按[文档维护流程](docs/development/documentation.md)审查，保留真实失败与未执行项。

## 5. 交付

在 PR 记录源码、配置、工具、命令、退出结果、原始证据与剩余限制。证据保留一份可恢复原件或紧凑归档，注明来源和成员清单。支持按精确器件、板卡和模式声明。未执行实板保持 `not_executed`。本地 CI、远端检查、分支保护和发布状态各按实际结果记录。沿用现有 PR、合同与证据入口，避免重复台账。
