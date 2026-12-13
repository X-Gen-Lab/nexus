---
id: development.cross-vendor
type: reference
audience: maintainer
source_language: zh_CN
---

(development.cross-vendor)=
# 0.4.0 跨厂商候选与迁移

本页记录跨厂商装配和应用迁移边界。版本号供 CMake 精确匹配，正式发行仍须通过[路线图](roadmap.md)中的全部门禁。五个 HIL 镜像覆盖 NUCLEO-F103RB、启明 V3.1、GD32403Z-EVAL 和梁山派，物理资格为 `not_executed`。GD32F403 修订相关勘误保持 `errata_not_assessed`。

## 重新装配应用

从 0.3.0 升级时，固定 SDK 的提交和归档摘要。在新目录使用 `find_package(Nexus 0.4.0 EXACT CONFIG REQUIRED)`，按原有 schema 2 TOML 重新生成并编译全部应用对象。每个工具链和装配使用独立目录。不得混用旧的启动对象、生成头或静态库。参见[消费指南](../guides/use-source-sdk.md)。

## 判断平台是否可运行

生命周期所有者串行执行启动、暂停、恢复和停止。将 `nx_platform_ready()` 检查与接收工作放在同一串行边界内。返回假时仍须推进排空和恢复。它只报告协调器已知的运行阶段，不探测硬件，也不代替应用关闭并发入口。启动或停止失败后，保留原计划和存储，按返回结果推进清理。禁止以暂停和恢复跳过撤回失败。

直接使用 Core 的调用方继续零初始化 `nx_platform_lifecycle_state_t`。将原有 `started` 和 `suspend_phase` 访问改为用 `nx_platform_lifecycle_ready()` 判断准入，用 `stage` 诊断阶段。保留的资源只表明清理责任。停止前仍须按[借用合同](../explanation/ownership.md)等待结清和观察者退出。

## 验证不同板卡上的同一节点

先按[导出与验收](sdk-publishing.md)制作完整源码包与配套 wheel。参考工程 `tests/integration/robot` 将 Power 和 Chassis 的准入决定留在产品端。对每个角色保留同一份业务 C，仅切换装配。在 Native 运行故障场景，在 STM32F407 和 GD32F470 链接 GPIO 与 UART 镜像。另用单独的 UART 镜像核对新增 GPIO 带来的源文件变化。

查看每个节点的命令及输出。观察到超时后，仍有借用的请求要保留缓冲区并继续推进撤回。模型演示排空失败、隔离、恢复和重新准入。停止时先关闭入口，结清后才能完成退出。任一节点失败都会使总结果失败，其他节点的结果保持独立。模型和交叉链接都不能证明实板时序。

## 跨厂商 EEPROM 验证

[完整 SDK 验收](sdk-publishing.md)从同一归档编译共用的 AT24C02 读操作和 C++17 调用方。F103RB 和 F470ZG 使用外接器件软件工装，F407ZG 和 F403ZE 使用各自的板级装配。相同的七位地址 `0x50` 不代表引脚或有效时钟相同。写周期轮询只在地址 NACK 且确认 STOP 后重试。仲裁丢失不能向获胜者发送 STOP。撤回失败仍需显式恢复。

## 核对构建身份

SDIO 异步接口由绑定中的角色和对象类型决定。修改私有符号无需更改应用。已装配块控制器但未提供该角色时，`nx_factory_block_async()` 返回空指针。检出树的供应商导入校验器与被验证输入参与构建新鲜度检查。移到另一目录后，比较相同工具链、装配、源文件和选项生成的 BIN。非 Native 的 GNU 与 Clang C/C++ 构建将 Nexus 源码根内的 `__FILE__` 路径映射到 `nexus/` 下，保留行号。不修改外部应用路径。带调试信息的 ELF、map 和本地命令记录可含绝对路径。
