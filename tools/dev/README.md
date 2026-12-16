# 平台开发入口

安装[配套工具](../README.md)后，显式选择自己信任的源码检出。使用独立 SDK 时见
[应用消费指南](../../docs/guides/use-source-sdk.md)。

```sh
nx doctor --checkout . --target native
nx prepare --checkout . --preset native-debug --allow-network
nx configure --checkout . --preset native-debug
nx build --checkout . --preset native-debug
nx test --checkout . --preset native-debug
nx check --checkout . --preset native-debug
```

`prepare` 也接受单个 `--assembly`。仅完整写出 `--allow-network` 才允许下载依赖。
缺失 pin 时按[来源与选版](../../docs/development/dependencies.md)检查依赖路径和锁定版本。
`doctor --target arm` 检查 ARM 编译器，`contracts` 检查 Native 和 ARM。
制作可搬移包见 [`nx package` 发布流程](../../docs/development/sdk-publishing.md)。

仓库自动化和未安装 wheel 的检出使用同一执行入口 `python tools/dev/dev.py`，
可透传 CMake 原生参数。并行启动多个命令时，由启动方划分 `NEXUS_BUILD_JOBS`。
普通构建和测试日志写入 `build/quality/developer-commands/<执行标识>/`。
`build/quality/developer-command.command.json` 原子指向最近完成命令的日志与回执。

## 解析保留故障记录

`fault_decode.py` 在主机上校验并解码固定 160 字节的保留故障记录。应用为每次构建
分配唯一、非零的 16 字节标识，将 `const uint8_t nx_fault_build_id[16]` 保留在
未剥离 ELF 的只读 LOAD 中，并将相同字节传给捕获入口。保存完整 ELF 和该次构建
的来源记录。原始解码验证长度、提交字、CRC、版本、保留字段和标识。

```sh
python tools/dev/fault_decode.py fault.bin --elf firmware.elf \
    --provenance build/target/quality/build-provenance.json
```

`--elf` 核对镜像内标识后才用 `arm-none-eabi-addr2line` 解析有效核心帧的 PC／LR。
`--provenance` 进一步验证已保存的构建清单及原有文件，要求清单包含传入 ELF 的
准确字节和已解析配置，输出 ELF 与配置的 SHA-256。`dev.py build --record-provenance`
生成此格式。原始记录的 CRC 和构建标识用于损坏检查与匹配。

`--redact` 只输出 `version`、`sequence`、`flags` 和 `build_id`，可以同时要求
镜像及来源核对。它保留原始文件且不运行符号解析。原始记录、完整 JSON、ELF、
构建清单与诊断日志的访问和披露由产品管理。

## 本地 Native 矩阵

```sh
nx verify --checkout . --jobs 4 --parallel-modes 2
```

默认执行 Debug、Release、ASan+UBSan 和 TSan。可用 `--presets native-debug native-release`
指定部分模式。各模式与 TDD 门禁检查配置、构建和测试预设指向同一目录，持锁直接调用
CMake 编译完整默认目标，然后通过 `native_contracts.py` 核验本次 CTest 和 GoogleTest
用例。工具域、ARM、独立消费和 HIL 各自验收。`nx verify --sdk-prefix` 只核对 SDK 包。

`--jobs` 指定整个矩阵的编译 CPU 预算，省略时依次使用 `NEXUS_BUILD_JOBS`、
`CMAKE_BUILD_PARALLEL_LEVEL` 或可用 CPU 数。预算不能超过当前进程的
CPU affinity／Linux cgroup 限额。并行模式平分预算，例如 4 个 job 和 2 个模式时，
每个模式分配 2 个 job。默认每个模式预留 4096 MiB 的准入预算，仓库脚本 `dev.py matrix` 可通过
`--memory-per-mode-mib` 调整；该值与当前可用内存共同限制同时运行的模式数量，
属于并发准入估计，不是操作系统施加的内存上限。可用内存无法确定时须选择
`--parallel-modes 1`。

普通 TDD 门禁在锁内识别已配置的 Native 目录。相同 preset、工具链与缓存复用
Ninja 图，源码、头和配置文件的变化由原生依赖处理。构建身份变化或第一次运行时
重新 configure。每次门禁仍重新执行合同并生成本次测试报告。

外部应用显式消费 Source SDK 时先验证整包。验证通过且配置身份相同，复用既有
Ninja 图；SDK、preset、工具链或缓存身份变化时重新配置。验证失败保留原缓存和
配置记录，便于修复后使用同一入口重试。

各预设必须使用互不包含的独立构建目录。`configure`、`build`、`test`、`check`、
TDD、Native runtime 和矩阵使用相同的 `.nexus-build.lock` 内核锁；组合命令持锁至
全部阶段和报告发布结束。同目录的其他托管执行立即拒绝，不同目录可以并行。
配置的 `-B` 和测试的 `--test-dir` 覆盖也按实际目录加锁。
`configure` 的 `-S` 只能选择当前平台源码；外部工程使用创建命令给出的 CMake 入口，
避免从另一份源码的同名预设取得不同构建目录。

POSIX 上，组合命令仅向自己启动的子进程传递真实锁描述符，子进程核对规范路径与
文件身份后复用锁；环境变量本身不能跳过加锁。同线程调用可以重入，其他线程不
自动继承所有权。异常或取消完成排空后释放锁。Windows 独立命令使用文件锁；
嵌套托管命令明确拒绝，需要 POSIX 描述符继承，不能据此声明 Windows 矩阵通过。
直接运行 CMake／Ninja／CTest 不参与这项协调，调用者仍须保证目录独占。
任一模式失败即取消本次矩阵的其他在途命令；SIGINT／SIGTERM 会排空本次拥有的子进程并返回 130，不影响其他构建目录的进程。

每轮矩阵在 `build/quality/native-matrix/<执行标识>/` 保存阶段日志、命令回执和
`execution.json`。各模式直接把本轮合同报告、CTest 和 GoogleTest XML 写入新建的
`<预设>/runtime/`。汇总时核对报告中的 SHA-256，缺失或变更会令矩阵失败。
`dev.py matrix --output <新目录>` 可以指定位置，已有目录会拒绝复用。

```sh
python tools/dev/dev.py support --assembly tools/configure/assemblies/qiming-baremetal-uart.toml
python tools/dev/dev.py docs check
```

仓库中的 `check` 执行整仓风格检查和 `tdd_gate.py --all`。提交钩子的工具域选择、
合并与交付要求见[工程手册](../../docs/reference/contracts/engineering.md)。

`create` 创建外部工程。普通 configure／build 不自动生成完整来源归档。
需要用于设备操作的精确映像身份时，显式传入 `--record-provenance`。
`flash`、`debug`、`monitor` 默认准备可审查的操作，通过各自显式执行选项接入设备。
设备身份、探针、串口和映像必须匹配；规划或链接不能建立物理 HIL 通过状态。

## 核对反馈耗时

`timings` 只读已有记录。默认统计进程区间并集，扣除任务间的空闲。加 `--target`
后还会从最早开始计到最晚结束，包含中间等待。仅选择同一轮、同一时钟的记录。

| 目标 | 观察范围 | 上限 |
| --- | --- | --- |
| `module` | 单模块反馈 | 30 秒 |
| `incremental` | 日常增量编译及聚焦测试 | 3 分钟 |
| `commit` | 含标准钩子的单次 `git commit` 进程 | 5 分钟 |
| `pr-warm` | 热缓存 PR | 15 分钟 |
| `pr-cold` | 冷缓存 PR | 25 分钟 |
| `integration` | 完整本地集成 | 75 分钟 |

```sh
python tools/dev/dev.py timings --target module build/quality/developer-command.command.json
python tools/dev/dev.py timings --target incremental "$build_receipt" "$test_receipt"
python tools/dev/dev.py timings --target pr-warm ci.json security.json --json latency.json
```

第一条只计最近一个命令。多步操作分别保留每个进程的 `receipt.json` 路径，
将本轮编译和测试路径分别赋给 `build_receipt`、`test_receipt`。子步骤只能说明
所选区间。提交使用包含钩子的单次 `git commit` 回执。集成命令自动报告规划到
判定的时间，离线核对时只传整条 `verification.py execute --profile integration`
的外层进程回执。

PR 使用已下载的 GitHub Actions 单次工作流运行 JSON，包含 `CI` 及同一提交实际
触发的 `Security Analysis`。若未触发后者，省略 `security.json`。工具按最早
`created_at` 和最后 `updated_at` 计算，包含排队时间。先核对同次 Native 各模式
的 `ccache/report.json` 中的 `cache_state`，再选择冷、热目标。状态混合或不明时
不作冷、热对比。若导出未带仓库或 PR 编号，须另行核对两次运行的归属。

成功完成后，耗时不超过上限显示 `within_target`，超出显示 `over_target`。
失败或未完成显示 `unavailable`。耗时比较不改变门禁结果。正式发行独立验收，
见[验证计划](../../scripts/ci/README.md)。

## 最小公开消费工程

```sh
python tools/dev/dev.py create --public --board stm32f407_qiming_v31 \
    --clock hse8-pll168 --gpio led0 --source /absolute/path/to/nexus \
    --output /tmp/my-nexus-gpio
```

使用所选 Board 已有的 GPIO binding；clock 与 binding 由所选平台自己的 resolver
验证。该固定 baremetal 工程使用强类型 factory 读取授权 GPIO snapshot，再停止平台，
不需要私有模板、Native 模型、RTOS 或可选中间件。它是最小公共接口消费资料，不是
产品闪灯应用，也不建立实板资格。`--output` 必须是平台外的新目录。

可用 `--sdk-prefix /installed/prefix` 替代 `--source`，只能选择已验证的可发布 SDK。
来源冲突、配置拒绝或输入变化时拒绝创建，并只清理本次独占创建的目录。按终端输出
先运行 configure，再运行 build；`--json` 的命令数组按名称选择，不依赖 JSON 键顺序。
所选版本有 commit 身份时，configure 命令固定 `NEXUS_EXPECTED_SOURCE_REVISION`。
`.nexus-template.json` 保留复制文件摘要、选择来源及本次验证，不表示已经构建或运行。

构建输出保存在 `build/`，成功报告不作为缓存。独立构建树可以复用已验证的工具和
依赖准备。更多配置、设备操作及 SDK 合同见 [工具参考](../../docs/reference/configuration/tools.md)。
