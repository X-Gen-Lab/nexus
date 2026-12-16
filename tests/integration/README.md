# 平台集成合同

本目录验证独立工程、配置生成、CPU／ABI、真实内核、目标链接和安装 SDK 的组合。
测试消费生产 CMake 图与实际平台实现，场景输入和可观察结果由各叶目录说明。

| 目录 | 维护内容 |
| --- | --- |
| `c_api/` | 真实 C11 公共接口消费、原子与生命周期组合 |
| `arch/` | CPU runtime、布局和 ABI 编译／链接探针 |
| `kernels/` | 内核端口、上下文、MPU、安全域与低功耗组合 |
| `assemblies/` | TOML、Board、静态实例、factory 与精确外设模式 |
| `sdk/` | 来源选择、导出、搬迁及独立公开消费者 |
| `protocols/` | 网络对端、TLS／MQTT、持久化和升级镜像 |
| `providers/` | 厂商库比较、寄存器模型与外置包接入 |
| `resources/` | 静态尺寸、内存区域、ELF 预算、报告及 HIL 工装准入 |

Native 构建将独立 C11 程序与行为测试一起注册到完整 CTest 图。真实 FreeRTOS
POSIX port 和 STM32、GD32 模型有各自执行目标；仅配置输入和独立 ARM 工程由工具域及
相应叶入口驱动。读取每个场景的源码、编译宏与 README 确定其验证范围。

FreeRTOS V11.3.3 的 POSIX 端口用动态分配的线程标记识别任务。进程退出时
删除线程键会遗失标记，取消停在时钟信号处理中的任务还会触发析构释放。
仅 Native 夹具从锁定源文件[派生端口](kernels/os_freertos_runtime/prepare_posix.py)，
使用线程局部的无锁原子标记。任务切换时在唤醒前发布目标线程，时钟线程在同一
临界区内发送信号，避免读取正在复用的任务控制块。停止标志采用原子操作，主线程
先消费退出信号再恢复信号掩码。派生文件按补丁摘要隔离，并随 Native 目标插桩。
修订由[端口登记](../../dependencies/reviews/revisions.json)追踪。上游原版通过
任务回收和进程退出的 ASan、TSan 用例后移除补丁及派生步骤。

在仓库根、锁定工具与选定依赖准备完成后，配置并构建 Native 目标，再执行完整
运行期计划：

```sh
python tools/dev/dev.py configure --preset native-debug
python tools/dev/dev.py build --preset native-debug
python scripts/ci/native_contracts.py --preset native-debug
```

Python 集成域通过现有工具执行器运行。它逐项核对目录中的 `test_*.py`。
包内模块由 unittest 发现。独立工程无需添加 Python 包标记，在
[`STANDALONE_MODULES`](__init__.py) 登记相对路径后，执行器会按完整模块名
运行每个入口。新增未登记、重复登记、已删除或已迁入包的独立入口都会使检查失败。
共享的 `resources/test_evidence_support.py` 只提供 ARM 链接夹具，在
`SUPPORT_MODULES` 标明。回执保留它的空用例列表，实际判据由调用夹具的测试执行。

```sh
python tools/testing/run_tool_tests.py --suite integration \
  --report build/quality/tools-integration.json
```

SDK 携带的规范消费者由 `cmake/package/verification` 与包导出声明维护。这里编排
并验证同一份输入。外部应用示例由 `nexus-examples` 维护其装配和产品组合。

`providers/declarative_gd32f470` 是显式跨厂家软件参考，生产范围见[精确平台支持](../../docs/reference/platforms/support.md)。
主机模型观察软件行为，ARM ELF 观察编译、链接和资源，物理 HIL 需要
绑定实际 PCB、station 与镜像。每次保留实际命令、返回码和对应产物。
