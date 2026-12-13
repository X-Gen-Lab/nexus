---
id: reference.contracts.engineering
type: reference
audience: maintainer
source_language: zh_CN
---

(reference.contracts.engineering)=
# 平台工程手册

Nexus 只维护可复用的嵌入式机制。应用、任务、协议策略和私有 PCB 数据由外部工程维护。
生产代码采用 C11 和必要的启动汇编；公共接口不暴露厂商类型。

## 构建与配置

TOML schema 2 是装配输入，JSON 保存芯片和板级事实。集中式 Python 配置器验证资源，
生成不可变配置、静态实例和强类型 factory。SoC、Board 和固件算法直接使用 C。
CMake target 是软件依赖的唯一权威。初始化不启动调度器，factory 查询不初始化硬件。

保留厂商仓库、精确 gitlink、来源锁和许可证。按装配准备、编译和导出依赖。
未选择的库存留在仓库。生产范围以精确器件、板卡和模式为准。

## 测试保留规则

新增行为和缺陷修复先执行可复现的 RED，再实现 GREEN，随后重构。
C 合同使用 GoogleTest／GoogleMock，工具使用 Python unittest。
模拟外部硬件和内核边界，直接执行真实平台实现。

保留所有权、取消、超时、IRQ、DMA、停止失败、故障恢复、实例隔离和资源预算的回归。
纯 C 公共头、ABI、向量和链接检查也必须保留。不要只按测试数量或文件名删除用例。
共享算法的通用断言按实现类别执行；编译配置变体只补充各自差异的断言。

废弃功能应同时删除入口、实现、测试、构建配置、打包清单和文档。
等价重复断言只保留一处权威；有独立故障路径或编译上下文的测试不是重复。
历史报告保存在固定 Git 提交，不在当前源码树重复保存归档、恢复包和任务台账。

## 自动化入口

安装开发工具后启用标准 pre-commit 和 commit-msg hook。不得跳过 hook 或自动暂存修复。
提交检查读取完整暂存区，执行格式、注释、文档、工作流和行为检查。
提交门禁只配置、构建一次，执行完整 Native CTest 和受影响的完整工具测试模块。
hook 与 Native CI 共享同一 CTest 计划，并逐例核对未过滤的 GoogleTest 发现和 XML 身份。
普通固件实现不触发整套辅助工具域；公共头和声明事实选择配置合同与一次全局支持检查。
已修改的测试模块完整执行，已知工具实现按维护映射选择模块；未知路径或缺少已知覆盖
保守执行完整域。提交报告明确标记 `commit-tools` 和 `qualification=false`，不冒充
整域通过，也不按用例名称过滤。文档仍检查配置示例和双语完整性。

合并或交付前独立执行完整工具域、相关 ARM 链接和 Source SDK 消费者。
`--all` 与 `--tools all` 始终执行 testing、configure、ci 三个常规工具域。
快速提交不能替代这些验收。
权威范围选择在 `tools/testing/run_tool_tests.py`，不能临时绕过或复用成功报告。

```sh
python tools/dev/dev.py check --preset native-debug
python scripts/ci/tdd_gate.py --all --preset native-debug
```

两条命令共用完整 Native 和三个常规工具域，`check` 先执行整仓风格检查。
完整 CI 在三个常规工具域之外分别执行 integration 和 freertos，文档 job 执行文档用例
和严格双语构建。工作流合同由 ci 域维护。Native 矩阵分别执行
native-debug、native-release、native-asan、native-tsan 的完整 CTest 计划。
Native 模式不重复执行与模式无关的工具测试。ARM 和迁移后的 SDK 消费者验证独立执行。

`doctor` 只诊断所选工具和环境，不扫描全部装配、不生成维护报告。普通 configure／build
只保留必要日志和真实返回码；设备操作需要精确映像身份时显式传入 `--record-provenance`。
全局能力与派生文档一致性由 testing 域集中检查一次，局部外设测试不再扫描整个平台。
格式、实际行为和资源边界必须保留，不为维持工具数量保留无用报告或重复包装。

输出必须新鲜、非空，保留实际返回码。缺失工具、跳过用例和旧报告不能建立通过状态。
最多使用分配的并发预算，避免多个构建同时占满内存。

`dev.py configure` 只配置当前平台源码根，拒绝指向其他工程的 `-S`。外部产品使用
其显式 CMake 命令，保持产品源码和平台托管构建的责任分开。

## 对照执行计划与回执

在干净检出根目录运行 `python -B scripts/ci/verification.py plan --base "$(git rev-parse HEAD^)" --run-id 1`。把每次本地运行的编号换成独立值。在 `build/verification/plan.json` 查看改动两侧的归属、选择理由、预计成本和报告路径。PR 同时考虑贡献分支及实际合并树的变更。只有已审的纯正文和私有行为用例改动可以缩小既有作业范围。基线不明、生成器、公共接口、工具链或未知输入走完整矩阵。

`CI Status` 始终检查作业状态，再从同一源码重算计划。每个执行者校验本次报告，将计划摘要、检出身份、运行编号、尝试次数和制品摘要写入独立回执。源码 SDK 和提交风格检查使用贡献提交，其余作业使用实际检出。缺失、重复、取消、失败或跨次复用不能放行。重跑时执行整轮。独立的 Security 工作流另行核验。

每种 Native 模式在自己的构建树内按实际目标分组，共享已编译的依赖并检查默认目标。两种静态分析分别按编译上下文分组。装配分块在归档前比对文件内容，保留每个夹具的目录、预算和失败输出。历史耗时只用于排序和估算。

解开前后两轮的计划、汇总和装配制品，各自保留 `plan.json`、`summary.json` 与 `assemblies-*` 子目录。在检出根运行 `python -B scripts/ci/assembly_evidence.py --shadow BEFORE AFTER`。两侧的目标来自 CMake File API，实际头文件依赖来自 Ninja。只有可配对的观测图才建议局部镜像和上下文。缺失的图和条件分支不能证明无影响。影子结果不替换完整门禁。

## 并行构建的目录所有权

托管 configure／build／test／check、TDD、Native runtime 和 matrix 共用每个规范
构建目录的内核锁，直到所有阶段和报告发布完成。同目录的独立托管执行立即拒绝，不同目录
可以并行；日志独立不替代构建目录互斥。

POSIX 嵌套命令通过真实文件描述符继承并核对目录与文件身份；同线程组合可重入，
其他线程不自动继承。异常或取消完成所属进程排空后，关闭最后一个描述符才释放锁。
Windows 独立命令使用文件锁，嵌套托管执行明确要求 POSIX，不据此声明 Windows
矩阵通过。继承描述符表示同一编排内的委托；父编排必须串行执行同目录子阶段，
共享同一委托描述符的子进程之间不自动互斥。直接 CMake／Ninja／CTest 不参与该协议，
调用者必须保证目录独占。

## 代码与审查

沿用 .clang-format、.editorconfig 和反斜杠 Doxygen 风格：80 列、四空格、同行花括号。
注释说明约束、所有权和硬件顺序，避免逐行复述代码。禁止重新设定历史风格债务基线。

优先复用经审核的官方 HAL／LL，厂商 handle 留在实现内部。一个控制器只有一个硬件 owner。
借用一直保留到最终 SETTLED；取消和排空失败不能提前回收缓冲。应用拥有调度和恢复策略。
中断、生命周期、存储和并发改动须独立审查。普通重构的验证成本应与实际风险相称。

## 交付边界

Native 验证软件模型，ARM ELF 验证编译、链接和资源，Source SDK 验证独立消费。
它们不能替代真实板卡上的时钟、延迟、吞吐、功耗和故障测量。物理 HIL 保持 not_executed。
PR 记录当前变更、真实验证结果和剩余限制，不维护重复的候选发布或任务台账系统。
