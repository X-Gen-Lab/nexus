# 平台测试架构

测试验证当前保留合同；固件保持 C11／必要汇编，GoogleTest／GoogleMock 仅在主机
使用 C++17。器件、板卡与模式以[支持范围](../docs/reference/platforms/support.md)为准。

| 位置 | 证明范围 |
|---|---|
| [behavior/](behavior/README.md) | 按 Core／Arch／I/O／OS／SoC／组件归类的真实 C 行为 |
| [integration/](integration/README.md) | C11 消费、CPU／ABI、板级装配、真实内核、链接预算和安装 SDK |
| `cmake/` | 共享测试目标、生成配置、精确 GoogleTest 计划与 CTest 注册 |
| `support/native/` | 显式主机模型、测试 Board 和装配 |
| `support/arm/` | F4 CPU、CMSIS 宿主边界与指令探针支持 |
| `support/network/` | TLS／MQTT 对端夹具及测试凭据说明 |

Native 需要 `test_support=True`、CLI `--test-support` 或 CMake
`NEXUS_TEST_SUPPORT=ON`。四个 Native preset 继续执行主机合同，不成为第二个生产
SoC。模型与 production C 共享实际实现，不能另写一份成功算法代替被测代码。

保留拒绝、部分失败、取消、迟到 IRQ、排空失败、隔离和实例独立性回归；退出平台
专属用例与失去用途的旧路径断言删除。删除测试需说明旧合同已退出或已有等价独立
覆盖，不以测试数量减少作为验收。

测试源码目录调整后，已有 ExternalProject 子构建可能仍缓存旧源码路径。使用新的
构建目录，或在保留原始报告后清理对应子构建缓存，再由维护命令重新配置；不要为
失效缓存增加旧源码目录或兼容转发层。

`behavior/` 依被测模块和实现类别分层，`integration/` 依跨模块消费场景分层。
共享模型只保存硬件或外部依赖边界，测试断言与所属行为或集成场景一起维护。

普通入口为 `tools/dev/dev.py test --preset native-debug`，行为提交按
`python scripts/ci/tdd_gate.py --all --preset native-debug` 执行既定完整门禁。
hook 与 Native CI 共享同一完整 CTest 计划。CMake 从集成目录的可执行目标与
GoogleTest 聚合目标分别生成 `google-contracts.json` 的 `standalone` 和
`executables`。运行时逐项核对 CTest 命令、独立 C 程序、未过滤的 GoogleTest
发现结果和新 XML。独立 C 程序单列在 `execution.json` 的 `standalone`，
不重复计入 GoogleTest 用例数。

ASan+UBSan 和 TSan 检查实际编译数据库，强制在首个错误停止，拒绝 CTest
覆盖失败退出码和检查选项。`instrumentation.uninstrumented_external` 记录
未插桩的外部依赖对象。运行成功不证明这些对象内的访问已被检查。RED
必须是实际预期行为失败；GREEN、新报告和完整执行身份分别保存。空、跳过或旧报告
不能替代通过。规则见[工程手册](../docs/reference/contracts/engineering.md)。

模型检验软件行为，ARM 检查实际向量与链接，SDK 检查独立消费；实板另绑 PCB、
station 和镜像。源码迁移不继承旧结果，当前物理 HIL 仍为 `not_executed`。

Python 的配置与工程工具回归分别就近放在 `tools/configure/tests/`、
`tools/testing/` 和 `scripts/ci/`。集成用例的执行入口见[集成合同](integration/README.md)。
FreeRTOS overlay 与文档
分别由所属 CI 入口验证。具体范围和预算见[测试工具](../tools/testing/README.md)。
