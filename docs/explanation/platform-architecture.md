---
id: explanation.platform-architecture
type: explanation
audience: consumer
source_language: zh_CN
---

(explanation.platform-architecture)=
# 平台如何装配和运行

Nexus 是静态装配的 C11 MCU 平台。构建期选定硬件与容量，运行期保留真实设备状态和借用。应用取得只读接口后，直接调用选定实现；Platform 负责装配与生命周期。

![平台职责与外部产品边界](../assets/diagrams/platform-architecture.svg)

## 职责与状态

| 层 | 负责什么 | 保持外置的内容 |
| --- | --- | --- |
| Core | 结果、单调 deadline、请求发布和稳定 epoch | 硬件、内核和产品策略 |
| Arch | IRQ 状态保存恢复、屏障、原子和显式 CPU 能力 | 外设和 scheduler |
| SoC | 精确器件、时钟、启动、内存、IRQ/DMA 与控制器 | PCB 接线与产品角色 |
| Board | 已审 PCB 路线、晶振、电气条件和安全电平 | 业务配置和未知硬件事实 |
| I/O | 公共领域类型、只读 face 与操作合同 | 厂商 Handle 和可变实现状态 |
| 可选 OS | 等待、通知及真实后端对象 | 应用任务、深度、栈与停止策略 |
| 可选组件 | 经窄端口复用的算法、设备协议和 owner | 产品协议寄存器、校准、密钥与分区 |
| 外部产品 | main、worker、预算、区域、执行与恢复 | 平台内部实现 |

图中从 I/O 到 SoC 的箭头是运行时通过接口调用选定实现。编译时，公共 I/O 合同依赖 Core，各领域实现可私有使用 Arch。SoC provider 编译时依赖公共 I/O 和所需的私有厂商 SDK。Core 公共类型独立于 Arch、SoC 和 OS。组件通过公共端口访问设备，应用按需选择 OS。[构建模型与目标依赖](build-model.md)

启用 `NX_ARCH_IDF_PSRAM` 时，Core 的请求实现先调用 Arch 的 `nx_arch_atomic_storage`，确认整个请求对象按字对齐且位于内部 DRAM，再访问原子状态。地址判定留在 Arch，公共请求接口不携带厂商类型。此限制只适用于该内存配置，不能据此推断载荷缓冲区的 DMA 资格。

## 构建期连接

一份 schema-2 TOML 表达应用选择，SoC 与 Board JSON 提供已审事实。解析器校验模式、时钟、pin、IRQ、DMA、内存域和预算，冻结为具名不可变 IR，再原子生成配置、静态实例、factory 和固定连接。CMake 拥有唯一翻译单元与软件依赖图。

![配置与原子生成](../assets/diagrams/configuration-generation.svg)

Board 和 SoC 不包含 Python 插件。通用主机工具只做校验与静态连接；硬件顺序、等待、回读、回滚和恢复直接用 C 实现。包、binding 与导出边界见[接入合同](../reference/contracts/integration.md)。

例如，启明 V3.1 裸机参考装配选定 `uart1`、IRQ 模式、115200 baud 和 32 个接收事件的容量。Board 确认 USART1 接到 PA9/PA10，装配选择如何使用这一路串口，SoC 的 C 实现推进实际收发。移到另一块 PCB 时要重新核对它授权的接线。[参考装配](../../tools/configure/assemblies/qiming-baremetal-uart.toml) · [Board 接线](../../boards/stm32f407_qiming_v31/README.md)

## 运行期访问

一个 controller 行为域只有一个 live owner。endpoint、GPIO view、逻辑 signal 和可选 face 引用已有资源，不再取得一份硬件所有权。每类实现共享只读 `ops`，每实例独立持有 `context`。

factory 按生成的强类型 ID 返回已有静态 face，不分配、不初始化、不探测设备。Platform 显式启动基础设施，不启动 scheduler。应用提供请求、buffer、执行者和等待；普通同步操作不承担未选择的队列、stream 或 OS 状态。

![静态 factory 与实例](../assets/diagrams/factory-instances.svg)

ACCEPTED 后请求和数据持续被借用，直到 acquire 观察 SETTLED。DMA 完成、线上完成和引用撤回分别证明；取消或超时不授权提前复用。观察者、控制 handle、通知发布者和 owner 还需完成各自的 join。见[所有权](ownership.md)。

## 启动、失败与停机

Platform 先完成所选控制器的准入，再对 System、共享资源和控制器执行有序启动。
中途失败按已经产生的效果逆序撤回；撤回失败继续保留原 owner、存储和恢复责任，
错误返回不表示硬件已经静默。

应用在停机前关闭新工作、推进已接受请求结清，并退出相关任务和观察者。
Platform 再停止所选基础设施；它不替应用终止调度器或提前回收借用存储。

![显式启动、停机与失败撤回](../assets/diagrams/platform-lifecycle.svg)

## Platform 与 Runtime

| 接入方式 | 平台提供 | 应用提供 |
| --- | --- | --- |
| `Nexus::Platform` | 精确 SoC/Board、选定 provider、静态 factory 和生命周期 | 应用源码、worker、区域、预算与恢复 |
| `Nexus::Runtime` | Core 和 I/O 公共类型、Arch 及所选 OS 适配，应用显式链接所用领域 | 启动、向量、时钟/内存、Board 与具体 provider |

每个构建目录只含一个工具链和装配，Runtime 与 Platform 互斥。自主管理装配可创建多个镜像，各镜像独立拥有 startup OBJECT。托管工程保留 IDF 的顶层 `project()`，由 `integrations/esp_idf/nexus` 注册组件。`cmake/SharedSources.cmake` 提供两个宿主共用的 Core、I/O 和 OS 源码定义。

## 架构决策与验证边界

新增器件时，先在所属 SoC 包声明可用 IP、封装和依赖，再由 Board 选择实际连线。已有模式可复用时，装配和验证从声明派生。新的运行语义仍须在拥有状态的领域实现，并用实际消费者检查。这样能把局部变化限制在对应包内，也能暴露确实需要更改公共合同的情况。

在自主管理模式中，Nexus 可以提供启动、系统时钟和所选内核的入口。在 [ESP-IDF 托管模式](../guides/esp-idf.md)中，IDF 拥有启动链、时钟、电源、内核、无线栈和镜像。产品拥有分区、任务、凭据和恢复策略。Nexus 只在运行中的任务内取得装配授权的资源。`platform/hosted/` 复用 Core 的生命周期计划，逆序清理失败时保留收条和首个错误。停止装配不关闭 IDF。独立 CRC 探针仍只验证标量算法与时钟回调。

## 当前实现位置

生产系列入口为 `soc/stm32/stm32f1/`、`soc/stm32/stm32f4/`、`soc/gd32/gd32f403/` 和 `soc/gd32/gd32f4xx/`。各系列在 `facts/` 维护器件事实。STM32 将系统机制和厂商配置分别放在 `system/` 和 `sdk/`。GD32F403 从包根的 `system.c` 启动系统，GD32F4xx 使用 `system/`。两者通过各自的 CMake 目标私有引入 `vendors/gigadevice/` 下的固件库。同一厂商内经核验的共享实现分别位于 `soc/stm32/common/` 和 `soc/gd32/common/`。Native 模型位于 `tests/support/native/`，需要显式 test support。

当前精确支持见[平台参考](../reference/platforms/support.md)，维护入口见[源码地图](../development/source-map.md)。文件或厂商库存在，不建立另一个型号、模式或实板验证结论。
