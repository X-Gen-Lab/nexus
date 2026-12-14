# 主机工具

在主机安装配套 wheel 后，使用 `nx` 选择[可信源码检出](dev/README.md)或
[独立 Source SDK](../docs/guides/use-source-sdk.md)。`--checkout` 运行该检出中的开发工具，
`--sdk-prefix` 先核对配套引擎身份。两个来源互斥，均不从当前目录隐式推断。

| 目录 | 责任 |
|---|---|
| nexus_tooling | `nx` 入口、来源选择、SDK 配对与供应商源码校验 |
| configure | TOML／JSON 校验、typed IR、静态配置与 factory 生成 |
| dev | CMake／CTest 入口、锁定依赖准备、外部工程创建、日常设备操作 |
| maintenance | 依赖来源锁、能力事实与接口版本检查 |
| measurement | ELF、接口保留和 Flash／RAM 预算测量 |
| hil | 实板工装准备、串口协议、采集、结果校验与相应 schema |
| documentation | 文档源检查、双语构建、图示与工具环境 |
| evidence | 构建和 HIL 复用的文件身份、严格 JSON、路径与原子写入 |
| testing | 开发、依赖、SDK、测量与 HIL 工具回归，按现有 suite 执行 |

在已准备锁定工具的仓库根执行
`python -m pip wheel --no-index --no-deps --no-build-isolation --wheel-dir build/wheels .`。
在独立应用中按[SDK 使用指南](../docs/guides/use-source-sdk.md)安装和验证。

配置工具回归位于 `configure/tests/`；CI 回归位于 `scripts/ci/`；文档回归由独立锁定
环境运行。`testing/run_tool_tests.py` 保持各完整工具域的统一执行和结果准入。

[主机依赖测试](testing/execution/test_host_dependencies.py)检查库之间的导入方向，
涵盖函数内导入、字面量模块加载、Native 适配器及 SDK 打包器与配对检查器。
脚本入口可以组合多个库，库不能反向依赖入口。测试不推断任意动态 Python 调用。
