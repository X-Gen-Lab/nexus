# 平台 CI

`ci.yml` 汇总 PR、main／develop push、nightly 和手动检查。远端 Actions 不可用时，
在准备好锁定工具的本地主机执行相同入口，保留真实返回码和新鲜报告。
工作流定义本身不代表执行成功。

| 工作流 | 责任 |
|---|---|
| build-matrix.yml | 四种 Native CTest／GoogleTest 模式、Arch／OS 编译检查、F4 板卡与外设装配、ESP-IDF 托管构建 |
| enterprise-tools.yml | testing／configure／ci 三个常规工具域，加 integration 与 freertos 独立范围，覆盖构建、依赖、SDK、预算和 HIL 工装 |
| quality-checks.yml | 与 hook 共用格式和注释规则；在真实编译数据库上运行静态分析 |
| docs-build.yml | 锁定工具、文档测试、Doxygen 和严格中英文站点构建 |
| docs-publish.yml | 复用本次 Pages 制品部署；main 手动入口只构建文档一次再部署 |
| security.yml | 依赖审计、CodeQL 和秘密扫描 |
| dependency-review.yml | 每月一次或手动对照顶层 gitlink、上游正式标签、镜像和 STM32Cube 配套 |

依赖维护者可在完整平台仓库根目录手动运行
`python -B -m tools.maintenance.upstream_report --online`。它只读当前提交与公开标签，
无需初始化子模块。月度工作流只上传本次 JSON，不修改来源锁、不创建升级 PR。
报告单列 Mbed TLS 锁中的 TF-PSA Crypto 与共用 Framework 镜像引用，递归检出仍由
准备器按实际选择核验。报告中的 `different` 包含组织修订和厂商配套。
新标签在镜像中缺失只作为观察结果。若查询失败、现有保留引用或组织修订与所选提交
不符、同名候选标签冲突或已有套件标签漂移，检查失败，维护者根据
`failures` 逐项复查对应仓库。正式标签按命名规则筛选，发行状态、许可、配套和
兼容性仍须在升级时按[依赖维护流程](../../docs/development/dependencies.md)审查。

Security Analysis 在 PR、push、合并队列和定时运行时执行 Python CodeQL、依赖审计和
秘密扫描。只有手动运行并明确选择 `include_cpp` 时，才另行跟踪 C++ 构建和分析。
需要 C++ 证据的独立审查须核对所选提交与实际分析结果。

ESP-IDF 使用 Ubuntu 24.04 上的 Python 3.12 与单独的依赖锁。变更计划从每份
ESP 装配解析芯片和板卡归属。只改装配时构建对应配置，修改独占板卡或芯片事实时
构建其全部配置。纯行为测试或经核对的正文不触发 ESP 镜像构建。共享输入、未知
变更、定时与手动运行覆盖全部配置。一个任务共享一次准备，缓存只保留发行归档。
每个装配使用独立构建目录。执行者核对镜像、启动与内核归属、输入和工件摘要，
汇总门禁重算计划并核对收条。软件证据不授予硬件资格。

其余构建、样式与依赖审计从 [同一版本文件](../actions/setup-build/.python-version) 选择 CPython。
构建准备先检查托管 Runner 的四个 GNU 驱动版本并记录摘要，再用 hash 锁一次安装
完整 Python 工具闭包，按 preset 核对递归依赖。独立工具合同另外选择环境锁指定的编译器。
分析器从签名源安装指定版本。更新前核对冷、热样本的工具身份和验证范围。
Runner 标签和版本检查不能证明整机镜像可重建。pip 和 ARM 归档缓存只保存可验证的下载输入。

同仓库 PR 的 Native 构建按 PR、编译器、构建策略和 preset 隔离 ccache 对象。
每次重新预处理，记录本次调用的命中数和编译回执。跨仓库 PR、主线、定时、
手动和 CodeQL 不使用这一对象缓存。CI 和 Security 只取消同一 PR 的过时执行。
托管 CI 和本地快速、集成计划的静态分析仅运行 clang-tidy。发行计划仍要求
clang-tidy 与 cppcheck 各自的编译上下文和报告。托管 CI 通过不能替代发行资格。

Native 的 Debug、Release、ASan／UBSan、TSan 各执行完整 CTest 计划一次。
GoogleTest 报告必须与未过滤的发现结果逐例匹配，缺失、陈旧、跳过和失败均拒绝。
与编译模式无关的 Python 测试分给两个独立 Runner。tools 执行 ci、configure、
testing，integration 执行兼容性检查、integration 和 freertos。两个任务并行，
各自准备锁定来源、上传工件和回执。汇总要求两份独立回执以及五域完整报告。
同机离线执行时，集成任务等待工具任务完成，保持原来共享检出的执行顺序。

两个任务分别从独立的临时目录读取上一轮模块耗时。缓存只保存域名、模块路径
和耗时，按任务区分并在成功后更新。首次无缓存时采用
[CI 49578234461](https://github.com/X-Gen-Lab/nexus/actions/runs/49578234461)
中 testing 和 integration 至少耗时 10 秒的模块作为初始排序参考，存放在
`scripts/ci/tool-history/`。模块是否执行由本次发现决定。没有历史的模块同样
必须结清，旧耗时与当次报告分开保存。

文档验证保持只读权限；普通 `documentation` 制品包含离线站点与报告，上传不代表
网站已更新。可信 `main` push 在文档验证和 `CI Status` 成功后，复用同次运行的
Pages 专用制品发布。只有部署 job 授予 Pages／OIDC 写权限，PR 不发布网站。
需要独立更新网站时，在 `main` 手动运行 `docs-publish.yml`；该入口不启动平台矩阵。
发布后核对线上中英文页面、搜索资源及源码提交身份，分别记录构建和公网验收。

普通 commit hook 读取完整暂存区，先检查所需工具，配置和构建一次，再执行完整
Native CTest。hook 与 Native CI 使用同一目录和计划，逐例核对 GoogleTest
发现结果及 XML 身份。公共头、声明事实和工具改动
选择完整相关测试模块，未知或缺少已知覆盖时保守执行完整域。提交报告不代表完整资格；
合并前通过 `--all` 独立执行完整工具矩阵、相关 ARM 与 SDK 验证。
CI 的完整 Native runtime 另由 `scripts/ci/native_contracts.py` 校验。
工具 job 只准备实际编译和生成输入，不重复完整 Native 执行；全局能力与文档一致性
检查只在 testing 域执行一次。依赖升级走普通 PR 和现有来源锁、许可证、消费者验证，
不再维护自动建议报告和虚构人员席位配置。

变更检测从本次验证计划直接生成装配矩阵。运行 `python scripts/ci/assembly_chunks.py plan`
查看分块、预设和摘要。普通装配按依赖闭包分组，按预设准备。Provider 批次按历史耗时
分配，预设为空。用 `python scripts/ci/assembly_chunks.py prepare --chunk <名称> --digest <摘要>`
核验该批 TOML 选中的全部锁定来源，显式添加 `--allow-network` 才会下载。
每块使用独立工作区，以 `python scripts/ci/assembly_chunks.py run --chunk <名称> --digest <摘要>`
复核计划并执行。每项保留独立目录、命令、退出码和产物。
单项失败继续检查其余独立项，整块失败。取消后未执行的项目保留原状态。
`build/assembly-results/report.json` 记录本次运行身份和各项结果。

Provider 装配通过 `provider_assemblies.py` 检查实际来源、链接和预算。
`declared_io_assembly` 与 I/O evolution 的精确配置保留真实编译入口。
SDK 的文件闭包和独立消费由 integration 工具域验证，不在各 Native 模式重复。
四个 Board 的 HIL prepare 只准备未绑定工装，
不能建立物理通过状态。

保留原始失败日志、JUnit、配置、ELF／BIN／map 和 SDK 验证结果。
历史候选晋升、归档运输、恢复和重复任务台账已退出当前平台维护范围。
版本发布和真实 HIL 仍需各自明确的范围及实际执行，不由普通 CI 隐式完成。
