# Nexus 平台维护

从当前分支的源码、目录 README 和本次差异开始。核实真实消费者、资源约束、不做的损失和非目标。
优先删除、简化、复用或组合已有机制。每个状态只有一个所有者，每项事实和决策只维护一处。
删除没有独立职责的转发。新增接口、配置、状态或依赖须说明必要性、维护责任和退出路径。
需求满足、适用门禁通过且剩余成本有依据时停止。

## 按问题查阅

- [使命](docs/explanation/project-vision.md)、[设计取舍](docs/explanation/design-principles.md)、[架构](docs/explanation/platform-architecture.md)和[版本范围](docs/development/roadmap.md)
- [所有权](docs/explanation/ownership.md)、[包与绑定](docs/reference/contracts/package-bindings.md)、[静态接入](docs/reference/contracts/integration.md)和[构建](docs/reference/contracts/build-system.md)
- [支持范围](docs/reference/platforms/support.md)、[资格边界](docs/reference/platforms/qualification.md)和[依赖来源](docs/development/dependencies.md)
- [开发与审查](docs/development/workflow.md)、[代码规范](docs/development/coding-standards.md)、[工程合同](docs/reference/contracts/engineering.md)和[双语文档维护](docs/development/documentation.md)

## 实施边界

- Nexus 维护通用机制。应用任务、协议策略、私有 PCB、认证、产品分区与恢复归产品。保护私有输入、凭据与产物。公开示例在 `X-Gen-Lab/nexus-examples`。
- Core 不依赖厂商或 OS，公共 I/O 不泄漏厂商类型。组件只使用公开端口。固件基础路径禁止堆、隐式调度和运行时注册。Board 和 SoC 包不引入 Python。生产与 Native 隔离。
- 按精确料号、封装、板卡、路由与勘误验证。优先评估官方库，说明直接访问寄存器的依据。保留硬件顺序、回读、屏障及失败恢复。控制器与传输只有一个 owner。
- 沿拒绝、借用、同域截止时间、IRQ／DMA 撤回、排空失败和重试核对责任。超时和取消不归还借用。公共契约、并发、时钟、生命周期、持久化与恢复变更必须独立审查。
- CMake 拥有生产源码图。保留来源锁、gitlink、许可和指定库存，仅显式准备所选依赖。退役时同步撤销实现、配置、构建、测试、SDK 导出与支持声明。

## 交接

- 按[验证分层](scripts/ci/README.md#验证分层)选择入口。开发先聚焦，普通 PR 按变更验证，完整软件交付用 `integration`。只有明确要求发行验证时才冻结 `release` 计划并安排独立冷复现。耗时目标用于排查等待，不得据此跳过检查或复用结论。
- 跨域并行先固定基线、合同、文件归属和独占构建目录。新行为和修复先做真实 RED，再 GREEN 和重构。C 用 GoogleTest／GoogleMock，Python 用 unittest。聚焦编译复用实际编译数据库，保存失败证据并如实记录顺序。
- 保留用户工作，检查完整暂存差异和删除项。执行 `python scripts/ci/style_gate.py <changed-files>` 与适用门禁。使用标准 pre-commit 和 commit-msg，不绕过、不自动暂存修复、不缩小验证范围或复用成功报告。`--tools none` 只用于单独运行 Native。
- 按工程合同评估风险和批准范围，门禁变更须独立审查。重要 PR 对照基线与候选的复杂度和实际维护任务，区分人工与 AI 演练。
- 冻结集成树后独立验收。相同配置下比较热路径的 Flash、每实例 RAM、栈和时间。用现有 PR 与一份可恢复证据记录源码、配置、工具、命令、退出结果及剩余限制。分列本地、远端、分支保护、实板与发行状态。未执行实板标记 `not_executed`。
