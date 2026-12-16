---
id: reference.configuration.generated-output
type: reference
audience: consumer
source_language: zh_CN
---

(reference.configuration.generated-output)=
# 生成 bundle 与读取方式

同一不可变 IR 原子产生静态连接和审查数据。应用只修改作者 TOML、Board/SoC事实或实现源码，不手工修补 generated 目录。

![配置与产物](../../assets/diagrams/configuration-generation.svg)

| 产物 | 用途 |
| --- | --- |
| `nexus_config.h` | 共享的芯片、时钟、内存和执行后端配置 |
| `nexus_bindings.h`、`bindings.c` | 静态对象和启停入口。用头文件读取实例的 `*_SELECTED` 和 GPIO 的 `*_MASK` |
| `nexus_image.h` | 需要镜像摘要 `NEXUS_IMAGE_SHA256` 时显式包含 |
| `nexus_factory.h` | 已选类别的紧凑 ID 与 getter |
| `nexus_factory_strong.h` | 类别独立的名义引用与强类型 getter |
| 领域生成头 | 所选组件/可选领域的明确公共接口 |
| `resolved.json` | 控制器、端点、选中路线、资源、预算与输入身份。按实例核对波特率、容量和中断优先级 |
| `resource-budget.json` 与布局输出 | 最终镜像资源检查的输入 |

未选类别不生成相应 getter/ID。factory 不分配、不启动设备；先检查 getter 返回，再按平台生命周期使用接口。CMake自动传递已选公共生成头的需要，组件实现私有要求不进入应用头闭包。

## 输出身份

`resolved.json` 的 `board_bindings` 连接实例与路线。`routes` 只列已选接线，控制器路线的 `modes` 和 `dma` 只描述所用模式和通路。端点独占的片选引脚无需虚构 GPIO 实例。读取 `controllers` 核对实际掩码、初始值和已选引脚状态。查看候选能力用 `list-bindings`。升级后重新生成整组文件。

`fact_references` 通过路径和 SHA-256 引用原始事实。按[装配合同](../contracts/integration.md)区分完整配置与有效装配的摘要，另用镜像清单核对实际编译和链接输入。

SDK解析与checkout可能有不同输入来源和配置摘要。审查真实输入，不删除身份字段来强行匹配。当前格式值见[SDK与格式合同](../contracts/sdk-format.md)。

## 生成、失败与增量

从所选源码根使用配置CLI的 `check`、`explain` 和 `generate`，传入自己的完整assembly与拥有的输出目录；命令参数见[工具参考](tools.md)。生成成功不等于编译或硬件执行成功。

拒绝或中断使该次输出失效，不能继续使用旧头或绑定。构建图跟踪 TOML、包事实和生成器，相同生成内容保留时间戳。ELF、BIN、map 和资源报告由固件目标维护，见[构建合同](../contracts/build-system.md)。
