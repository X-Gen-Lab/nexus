---
id: reference.contracts.build-system
type: reference
audience: maintainer
source_language: zh_CN
---

(reference.contracts.build-system)=
# 构建与镜像合同

一份作者 TOML、一个不可变配置 IR、一个静态 bundle 与一个 CMake 软件图共同描述所选平台。产品源码与组合由外部工程拥有。

## 输入与发布

配置是单写者事务：先保护作者输入、事实和配置代码，再变更拥有的输出。拒绝或中断不得把上一份输出暴露为当前配置。相同生成内容保留字节和时间戳；配置摘要不替代编译器或生成器源码身份。

CMake 拥有源文件列表和 target 依赖。包、事实、binding、公共配置代码闭包与组件登记都是明确输入。包导出声明只定义 Source SDK 的生产归属，不建立第二份编译图。

## 公开接入

| API/目标 | 合同 |
| --- | --- |
| `find_package(Nexus CONFIG REQUIRED)` | 验证所选来源并加载函数；请求版本时仅接受精确匹配；不创建装配 |
| `nexus_add_platform([NAME name] ASSEMBLY path)` | 建立唯一平台，可为 `Nexus::Platform` 所指的目标指定别名 |
| `nexus_add_runtime(ASSEMBLY ...)` | 显式建立 CPU Runtime 库；与 Platform 互斥 |
| `nexus_add_firmware(target [PLATFORM name] SOURCES ... [LIBRARIES ...])` | 选用该平台或其别名，省略平台时使用 `Nexus::Platform`。每个镜像分别声明源文件和附加库 |
| `nexus_apply_firmware_policy(target)` | Runtime 自建 executable 显式采用最终镜像策略 |
| `Nexus::ABI`、`Nexus::OS` | 分别表示二进制使用要求和所选 OS 后端 |

`Nexus::CoreTypes` 提供头文件和 ABI 要求。时间运算、请求、可选观察者、栈观察、故障观察和硅片准入分别选择 `Nexus::CoreTime`、`Nexus::CoreRequest`、`Nexus::RequestObserver`、`Nexus::StackObservation`、`Nexus::CoreFault` 和 `Nexus::Silicon`。可撤销资源计划使用 `Nexus::Lifecycle`。整平台协调由 `Nexus::Platform` 私有实现，应用只调用生成的启停入口。

`Nexus::IOContract` 只提供公共声明及其类型依赖。调用设备操作时链接具体领域，例如 `Nexus::IOGPIO`。CPU Runtime 下的 `Nexus::IO` 聚合公共 I/O 领域，独立扩展按需另链。生产 Platform 的聚合范围由装配决定。用目标的实际构建输入和链接命令核对选择。编译数据库还可能列出尚未构建的可选目标。

源码和安装 SDK 通过同一私有生产图接入。一个构建目录只允许一个工具链和装配。工具链先于 `project()`；创建平台不能切换编译器。应用不设置平台开发测试或 workload 开关。

SDK 创建后仍可被修改，后续消费边界必须检出变更、来源冲突、expected revision 不符和不允许的开发 fixture。同步边界内可复用已完成工作；持久成功标志、时间戳或父目录 marker 不能替代字节验证。

## 启动、策略与私有要求

Provider target 发布绝对启动源路径 `NEXUS_STARTUP_SOURCES` 与目标 `NEXUS_STARTUP_USAGE_TARGET`。Platform 的 `NEXUS_PROVIDER_TARGET` 只引用真实 provider。每个镜像各建 startup OBJECT，厂商头、器件宏和 HAL 配置保持私有。

CPU/FP/enum ABI 对相互链接对象一致。优化、IPO 与 compiler launcher 作用于实际编译目标；自有严格诊断与厂商代码分开。运行库、`-nostartfiles`、链接脚本和最终产物规则归 image，不能由公共平台接口泄漏给无关消费者。

组件目录拥有自身创建行为。单一登记给出逻辑 ID、入口和 target；绑定公共 API 与私有实现使用要求分别连接。普通组件不为链接目标再创造 TOML 开关。

## 编译与链接证据

构建目录的 `.nexus-build-owner.json` 固定源码根目录、装配路径、后端及已启用语言的编译器。切换装配或工具链时使用新目录。配置阶段通过实际探针检查指针宽度、字节序、枚举宽度和适用的 ARM 浮点调用约定。`Nexus::Config` 的 `NEXUS_BUILD_PROFILE` 属性指向构建记录，其中包括工具身份、CPU、各语言选项、优化、诊断和运行库。

ARM 镜像在调用目录的 `bin/` 下分别生成 `.elf`、`.bin`、`.map`、`.resources.json` 和 `.manifest.json`。核验清单时保留原构建目录、输入和工具。核对目标的实际 Ninja 命令、对象与头依赖、工具摘要和链接收据。相同源文件在不同宏、选项或头文件下的编译分别计入。CMake File API 描述目标关系，编译数据库记录候选命令，实际依赖和产物决定镜像内容。

## 公共 I/O 需求

通用 I/O 只消费 `NEXUS_REQUIRED_IO_DOMAINS`。具体模式映射由包 binding 和 typed IR 负责，不能给通用图增加 MCU 名称或厂商模式字符串。

装配按已选模式连接实现需要的目标。使用自供端口或在装配外组合组件时，按实际调用链接相应目标。公共头声明可见不代表已链接全部操作。

| 操作 | CMake 目标 |
| --- | --- |
| UART 字节、格式检查和唤醒 | `Nexus::IOUART`。特殊字宽、连续流和 RS485 分别选 `Nexus::IOUARTWord`、`Nexus::IOUARTStream`、`Nexus::IOUARTRS485` |
| 同步 SPI、I²C | `Nexus::IOSPI`、`Nexus::IOI2C`。`Nexus::BMP280SPI` 和 `Nexus::TMP117I2C` 分别声明所需端口 |
| 异步 SPI、I²C 请求与推进 | `Nexus::IOSPIAsync`、`Nexus::IOI2CAsync` |
| SPI 分段轮询、帧、DMA 事务 | 分别选 `Nexus::IOSPITransaction`、`Nexus::IOSPIFrames`、`Nexus::IOSPIDMATransaction` |
| I²C 软件总线恢复、目标模式 | 分别选 `Nexus::IOI2CBusClear`、`Nexus::IOI2CTarget` |
| ADC 单次采样、观察、连续流、分组采样 | 分别选 `Nexus::IOADC`、`Nexus::IOADCObserver`、`Nexus::IOADCStream`、`Nexus::IOADCGroup` |
| 基础块流、帧布局与二维 DMA 借用 | 基础块流选 `Nexus::IOStream`，帧操作选 `Nexus::IOFrameStream` |
| 同步 Flash 与区域、异步操作、维护 | 分别选 `Nexus::IOFlash`、`Nexus::IOFlashAsync`、`Nexus::IOFlashMaintenance` |
| 同步块设备、异步块传输、SDIO 控制 | 分别选 `Nexus::IOBlock`、`Nexus::IOBlockAsync`、`Nexus::IOSDIO` |
| USB 描述校验 | `Nexus::IOUSBProfile`，无需引入 Device 控制器实现 |

若具体控制器需要 DMA 或独占引脚才能完成传输或恢复，实现必须保留这些依赖。ESP-IDF 托管工程按[托管接入](../../guides/esp-idf.md)选择组件和模式。

## 增量与产物失效

| 变化/事件 | 要求 |
| --- | --- |
| 应用或平台 C 修改 | 只重编真实编译依赖 |
| TOML、包声明的事实或生成器修改 | 重新核验输入并拒绝陈旧 bundle。即使修改的是未选路线，也必须检查约束 |
| 生成内容相同 | 保留文件时间戳，避免无关编译 |
| 仅修改预算阈值 | 按新预算复审已有 ELF，更新报告和清单。复审通过时保留镜像，配置阶段仍检查 ABI |
| 检查器修改 | 按当前检查器重新测量，拒绝陈旧的配置绑定 |
| 布局修改 | 触发链接与资源检查 |
| BIN/map/资源报告/镜像清单缺失 | 原固件 target 恢复声明产物 |
| 配置/链接失败或取消 | 撤销该次拥有的无效输出，保留真实诊断 |

Ninja 单配置是维护的构建方式。Multi-Config 明确拒绝；其他生成器、Windows/macOS 路径或不同工具分发不因代码存在获得集成通过结论。

## 命令与目录所有权

完整 checkout 根使用 `python tools/dev/dev.py configure|build|test --preset <name>`。普通命令保留实际退出与过程日志；明确需要镜像来源绑定时选择 `--record-provenance`。

受控入口持有 canonical build directory 的同一 kernel lock，覆盖配置、构建、测试及报告发布。同目录独立调用拒绝，不同目录可在总预算内并行。POSIX 嵌套委派实际 descriptor；同线程可重入，其他线程不自动继承。共享一个委派 descriptor 的子阶段由父进程串行协调。Windows 嵌套受控执行明确拒绝；直接 CMake/Ninja/CTest 由调用者保证目录独占。

进程执行有有限并发与deadline。取消先停止并 join 所拥有的进程，再释放目录锁。工具准备可以明确联网；正常配置、构建与门禁不隐式下载依赖。

## 验证要求

C/C++ 行为使用实际 GoogleTest/GoogleMock；主机工具使用 unittest。构建图和策略修复需要真实小消费者及产物观察。固件仍为 C11，主机测试 runtime 不进入固件。

新 Board 验证接线和装配冲突；同 IP 新料号验证器件头、启动向量、缺失外设拒绝、ABI 与内存；新 IP 增加专有 reset/IRQ/DMA/停止失败验证；新家族验证启动合同、私有 SDK、精确器件和外部消费者。已知模型复用不得向公共解析器或图调度器增加 MCU 名称分支。

验证分别覆盖源码消费者、搬迁只读 SDK、CPU Runtime、所选 F4 目标及 C/C++ 边界；检查实际命令、startup 隔离、sections 和资源。重现性结论需要两个新目录、相同源码/工具字节和禁网条件下的实际构建比较，compiler cache 不能替代该结论。
