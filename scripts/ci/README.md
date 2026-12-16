# 工程门禁与真实执行入口

这些脚本把声明的工程合同连接到实际工具／构建／产物，不制造通过记录，也不自动
暂存或修复源码。日常入口仍是 `tools/dev/dev.py`，每次执行保留输入身份和原始失败。

| 入口 | 责任 |
| --- | --- |
| `style_gate.py`、`check_commit_message.py` | 完整staged格式、注释、文本与Conventional Commit |
| `tdd_gate.py`、`native_contracts.py` | 精确 index、完整 Native 执行、选定工具模块与真实 Google／CTest 发现 |
| `arch_compile.py`、`cortex_runtime.py` | 实际ARM CPU／ABI／指令与生产runtime闭包 |
| `os_resources.py`、`os_wait_cost.py` | 明确ABI／布局的真实链接成本，不推断cycles |
| SoC／provider runner | 手写精确装配、startup／资源／保留检查 |
| vendor／toolchain检查 | 固定来源、许可、输入与实际工具身份 |
| `qualification/memory_budget.py` | 私有预算拒绝与真实溢出验证，由公开 runner 复用 |

缺工具、空范围、skip-only、陈旧报告都失败。本地hook与CI执行相同规则；存在本地
政策不表示远端branch protection已开启。外部工具按已有lock预备，固件configure
不下载缺失依赖。

## 验证分层

| 场景 | 入口 | 执行范围 |
| --- | --- | --- |
| 模块开发 | `dev.py build --target` 和 `dev.py test -R` | 只给本次改动提供反馈 |
| 日常回归 | `verification.py execute` | 默认 `developer`，允许未提交改动，复用匹配的配置，重新执行全部 Native Debug 用例 |
| 普通提交 | `git commit` | 保留标准 staged 检查和 commit-msg，按暂存内容选择相应完整模块 |
| PR | 托管 CI 或本地 `--profile pr` | 按实际变更选取，未知范围保守展开 |
| 完整软件交付 | `--profile integration` | 在干净检出执行完整集成矩阵，包含四种 Native 模式和 ARM、SDK 检查 |
| 正式发行验证 | `--profile release` | 按冻结计划增加 Cppcheck，独立核验冷复现和发行审查 |
| 专项审查 | 手动运行 Security Analysis 并选择 `include_cpp` | 针对选定提交执行 C++ CodeQL |

日常集成交付到 `integration` 为止。只有交付范围明确要求发行验证时才启动
发行计划。需要比较旧版性能时，单列同配置实验及结论。`native-release`
是编译模式，和发行验证分开。核对[各阶段耗时](../../tools/dev/README.md#核对反馈耗时)
时保留冷、热状态和原始失败。达到耗时目标不能代替任何检查。

在已配置 Native Debug 的检出中，以下命令只编译和测试电流控制模块。

```sh
python tools/dev/dev.py build --preset native-debug --target nexus_current_control_test
python tools/dev/dev.py test --preset native-debug -R '^nexus_current_control_test$'
```

适用的 PR 和完整集成使用 clang-tidy。只有显式选择 `--profile release` 的计划才要求额外运行
cppcheck。两个分析器通过 `quality_tools.py` 读取 Native Debug 编译数据库，检查平台实现、
厂商接入层、已有的 POSIX 模型、C API 合同、ESP-IDF 主机入口、SDK 验证消费者
和机器人生命周期夹具。每次分析还在独占目录配置机器人的 Native Release
`power` 工程，保留 `node.c` 在两个工程中的各自命令。调度回执的 `context_id`
用于跨目录对账，`identity` 绑定实际编译参数和目录。后者不能由前者替代。
仅在目标数据库中出现的 SDK 工程、厂商源码和其他测试内部夹具不在这项
Native 分析范围内，仍按各自的编译、链接或运行合同验收。主机分析不授予
ARM、ESP-IDF 目标或硬件资格。

每个runner的参数和输出所有权以其 `--help` 与对应fixture合同为准。纯文档整理
运行相关文档检查；生产／工具行为变更先执行真实RED再实现GREEN。Native、ARM、
Source SDK、离线复现、候选与HIL的范围分别记录，不继承旧执行counts。

## 从计划到本地判定

在已准备所选依赖的检出根目录运行。用 `inventory` 查入口，`--detailed` 会实际展开
unittest，读取各模式的 CTest、GoogleTest 和静态分析清单。未生成的清单列在
`deferred`，发现条目不计为执行通过。各义务的 `claims` 对应计划内
`policy.claims` 的判据、风险和责任。空负载 ARM、独立消费者、不同构建模式和
不同分析上下文保留各自的身份。

在 Linux 准备好 Native 依赖后，按以下方式做日常回归。每轮使用新的执行编号和目录。

```sh
run=$(date +%s%N)
python -B scripts/ci/verification.py execute --run-id "$run" --output "build/verification/$run"
```

PR 和完整集成先按[维护流程](../../docs/development/workflow.md)
准备锁定的主机、ARM、文档、工作流和分析工具。设置 `NEXUS_DOCS_TOOL_PREFIX`
指向已安装的文档目录，准备匹配来源锁的 ESP-IDF、工具和 Python 环境，设置
`IDF_COMPONENT_MANAGER=0`。使用没有本次目标产物的独立检出，保留原有工作树。
各 Native 构建须能产生全新的 Ninja 记录，装配、SDK 和机器人目录也须未被占用。
`--output` 仅隔离本轮计划、日志和分片回执，不改变各工具的构建目录。

普通软件交付用下面一条执行命令完成计划、运行和判定。做 PR 验证时改用
`--profile pr`，把 `base` 设为实际目标分支提交。示例假设只比较最新一次提交。

```sh
set -eu
base=$(git rev-parse HEAD^)
run=$(date +%s%N)
python -B scripts/ci/verification.py execute --profile integration --base "$base" \
    --run-id "$run" --output "build/verification/$run" --jobs 8 --workers 2
```

总编译槽在并行任务之间平分，装配命令每组至少需要四个槽。
按可用内存限制 `--workers`。各项只执行一次，
保留首次错误，阻塞依赖它的任务。用 `python tools/dev/dev.py timings <日志目录>`
检查原始进程回执。集成命令输出从规划到判定的耗时，包含排队。
`execution.json` 只记录执行区间。并行任务的时长不能直接相加。

### 独立发行验证

在干净的发行候选检出中生成计划，核对源码、范围及首次输出的摘要。执行时
传入核对过的原始摘要。不同提交、计划、执行编号或轮次不能混用。

```sh
set -eu
run=$(date +%s%N)
out="build/verification/$run"
set -- --profile release --base "$(git rev-parse HEAD^)" --run-id "$run" --output "$out"
python -B scripts/ci/verification.py plan "$@"
sha=$(python -c 'import json,sys
from tools.evidence.identity import canonical_digest
print(canonical_digest(json.load(open(sys.argv[1], encoding="utf8"))))' "$out/plan.json")
python -B scripts/ci/verification.py execute "$@" --plan "$sha" --jobs 8 --workers 2
```

独立核对者可用 `python -B scripts/ci/verification.py qualify "$@" --plan "$sha"`
复核相同目录，或用 `python -B scripts/ci/verification.py inventory "$@" --detailed`
检查清单。发行检查完成后仍需核验独立冷复现和发行审查。
`plan` 不带 `--profile` 时属于现有 CI，与 `result`、`gate` 配套。保留计划摘要和
原始构建目录，独立复核须使用相同输入和工具路径。`decision.json` 的 `PASS`、
`FAIL`、`BLOCKED` 分别返回 0、1、2。缺证、运行中断、未做独立发行审查均不可
放行。硬件状态为 `not_executed`，`hardware` 不从软件结果取得实板资格。

## 重建依赖图与复验增量

基线和候选均使用完整 Git 提交号。`--arm` 可指向基线的 `build/affected-arm`
或保存其清单与输入记录的归档。`--ci` 指向含同一基线 `plan.json` 及全部
`assemblies-*` 目录的回执根。将构图时打印的规范摘要独立留存。

```sh
python -B scripts/ci/verification.py graph --base "$base" --arm "$arm" --ci "$ci" --output "$graph"
python -B scripts/ci/verification.py shadow --base "$base" --head "$(git rev-parse HEAD)" \
    --graph "$graph/graph.json" --graph-sha256 "$graph_sha" --output "$out"
```

`shadow` 只比较冻结提交。可再同时传入 `--full`、`--affected`，每个 JSON 对象
从镜像 ID 映射到独立实跑的 `passed` 或 `failed`。漏选、缺项、身份不符和未知输入
要求全量回退。两个结果文件只供 `shadow` 使用，没有实跑映射时不产生检出能力结论。

### 本地 CRC 快速反馈

显式使用 `--profile fast` 时，从完整集成计划开始。唯一开放的改动是干净提交中
`components/algorithms/src/crc.c` 的实现正文。保留原有头部与包含关系，遇到注释
边界、续行、预处理变化、工具路径覆盖、未知输入或不完整图时保留全量任务。
仅在直接编译边和目标依赖均指向同一 F407 装配、全部消费者都已对账时，才缩选
空负载装配并省去未使用 CRC 的纯 Provider 分片。预设工程可能还有其他目标，
全部保留。四种 Native 模式、独立 C 合同、SDK、clang-tidy、工具、文档和
ESP-IDF 仍按完整要求执行。链接器可能丢弃未引用的 CRC，行为由独立用例检查。

先在可信基线的完整集成验证通过后运行上面的 `graph`，将基线提交赋给 `base`。
独立复核基线、图和影子对照，使用留存的规范摘要 `graph_sha`。禁止从候选提供的
未知图现场生成信任摘要。在新的干净候选检出中执行下列命令。

```sh
set -eu
run=$(date +%s)
out="build/verification/$run"
set -- --profile fast --base "$base" --run-id "$run" --output "$out" \
    --graph "$graph/graph.json" --graph-sha256 "$graph_sha"
python -B scripts/ci/verification.py plan "$@"
sha=$(python -c 'import json,sys
from tools.evidence.identity import canonical_digest
print(canonical_digest(json.load(open(sys.argv[1], encoding="utf8"))))' "$out/plan.json")
python -B scripts/ci/verification.py execute "$@" --plan "$sha" --jobs 8 --workers 2
python -B scripts/ci/verification.py qualify "$@" --plan "$sha"
python -B scripts/ci/verification.py inventory "$@" --detailed
```

在 `plan.json` 查看 `impact.mode`、`excluded` 与 `fallbacks`。缺图或校验异常时
回退全量，未提交修改不能执行。复核必须重建原计划，错图或错候选会使判定失败。
发现漏选立即停用该策略，换用 `--profile integration` 在新目录完整复测。
即使回退全量，`fast` 的 `decision.json` 仍标记 `feedback_only`。PR、集成、
发行和实板各自使用原有门禁，均不接受该回执替代。

### 增量构建

使用新目录设置 `NEXUS_BUILD_CONTRACT_EVIDENCE_DIR`，运行
`python -B -m unittest -v tests.integration.resources.test_build_artifacts`，
在 `arm-artifacts-contract.json` 中核对无变化、预算、链接布局和源码变化的
编译、重链、资源检查次数与文件摘要。纯阈值仍须重新检查，未知依赖保守重链。
