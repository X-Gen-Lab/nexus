---
id: development.roadmap
type: reference
audience: maintainer
source_language: zh_CN
---

(development.roadmap)=
# Nexus 1.0.0 架构候选

本轮优先稳定[平台基础机制](../explanation/platform-architecture.md)，暂停扩充 MCU、内核和中间件。自主管理平台提供启动与设备装配，托管平台复用厂商启动链和内核，纯 CPU 使用者可独立选择 [Runtime](../guides/cpu-runtime.md)。生产支持按[精确料号、板卡与模式](../reference/platforms/support.md)核对。

新 ESP-IDF 产品优先保留原生启动、驱动和构建，按需复用独立组件。
现有 [Hosted 软件参考](../guides/esp-idf.md)维护既有合同，冻结扩展。
在同一芯片和工具链上比较相同的操作、失败恢复和退出责任，同时记录编译单元、
等待时间、镜像资源与迁移工时。有实际消费者且跨平台收益覆盖增量成本，才考虑
恢复扩展。仍有依赖则继续维护，独立组件能覆盖需求且消费者完成迁移后再评审退役。

[电机与轴控制](../explanation/motor-control.md)按 Tier 2 可选组件提交评审。
产品按需选择计算与交接，Core 保持通用。F407 的 PWM、ADC 和 IRQ 仍由既有
Tier 1 实现管理。该候选不扩大实板支持，也未取得硬实时或发行批准。

## 怎样比较一次迭代

在修改前固定源码、工具链、任务与验收条件。在同一 PR 分开报告三组对照。

| 基线 | 比较对象 | 要回答的问题 |
| --- | --- | --- |
| B1 产品范围 | 0.6.0 与候选 | 哪些成本随能力退役而消失，消费者迁移要付出什么代价？ |
| B2 架构 | 冻结候选与下一版，保留同等能力和配置 | 同一次局部修改少影响了哪些模块、产物和验证步骤？ |
| B3 产品价值 | 原生 SDK 与 Nexus，按[相同约束](../explanation/project-vision.md)比较 | 首次接入成本能否在产品周期内收回？ |

每次大改前后重复以下任务。逐项记录改动的责任模块、公共接口、配置事实、
手工步骤、构建与验证用时，以及新增实现和长期验证义务。未执行的对照保留为空缺。

| 任务 | 核对结果 |
| --- | --- |
| 单独接入 CRC | 校验同一组输入，列出实际需要的头文件、编译目标、链接成员、工具和交付文件 |
| 接入 SPI 传感器 | 在公开端口读出相同数据，标出需要硬件知识的代码 |
| 更换 UART 实例和 DMA 方式 | 核对新引脚、中断与 DMA 占用，检查旧资源是否仍被引入 |
| 从 STM32F407 迁至 GD32F470 | 用相同业务输入验证输出，列出可原样保留的应用代码和需要重验的硬件行为 |
| 恢复失败的异步请求 | 在等待超时和排空失败后跟踪借用，验证重试后何时可安全复用存储 |
| 接入一个新料号 | 区分新增事实、硬件实现和永久验证组合，核对未选产品受到的影响 |

早期产品验证目标是至少三位独立工程师覆盖两类真实消费场景。记录从取得源码到
首次构建、首次功能修改的用时，再分别计量从故障出现到定位、从定位到恢复的
用时。保留所需前置知识、求助、迁移成本和可复核反馈。自动化演练只能验证路径
可执行。样本不足时，明确哪些产品收益仍待验证。

先测单应用基线，再确定反馈预算。初步目标是本地空构建用时 1–2 秒，局部 LED
配置修改在数秒内完成，约定的无关改动不引发重编或重链。七个构建目录的历史
工作负载以总等待缩短至少 30% 为目标。CI 分别计量从提交到首次有效失败的时间、
完整验证等待和累计作业时间。以上目标有待同条件复测，既有验证义务保持不变。

## 升级应用

使用新的构建目录和配套主机工具。自主管理应用通过 `find_package(Nexus 1.0.0 EXACT CONFIG REQUIRED)` 加载源码包，重新生成绑定并编译所有对象。将 CPU 与浮点 ABI 留给芯片事实，删除平台装配中的 `[abi]`。整平台启停使用生成的入口，见[生命周期责任](../reference/api/core.md)。

| 升级位置 | 应用需要修改的内容 |
| --- | --- |
| 生命周期 | 从 `nexus/platform/lifecycle.h` 引入 `nx_platform_start_result_t`。Core 的 `NX_LIFECYCLE_STARTING` 和 `NX_LIFECYCLE_STOPPING` 合并为 `NX_LIFECYCLE_BUSY`，`NX_LIFECYCLE_DRAINING` 的序号已变。按名称判断状态，别持久化枚举序号。 |
| CPU | 改用 `nx_arch_features().security_state` 查询安全态。周期计数、缓存维护和内存保护分别按需[链接扩展](../reference/contracts/arch.md)。 |
| UART、SPI 和 I²C | `nx_*_port_service` 直接返回分派结果。移除 `_checked` 后缀，同步更新函数指针类型，检查返回值并继续观察请求结清。多段轮询 SPI 由 `nx_spi_transaction_transfer` 在访问硬件前校验描述符。外供端口按[实际操作链接](../reference/contracts/build-system.md)。 |
| Modbus RTU | 首次使用前将 `nx_modbus_rtu_t` 零初始化。发送故障后按[端口合同](../reference/api/components/protocols/modbus.md)结清借用，不能清零后重试。 |
| 总线执行观察 | `nx_owner_observer_t` 不再保存 `observed`。改用 `observer.observation.calls != 0` 判断是否已观察过 service，并重新编译消费者。 |
| 生成头 | 按[生成文件用途](../reference/configuration/generated-output.md)包含实例选择或镜像摘要所在的头文件。实例的 `*_BAUD`、`*_RX_CAPACITY`、`*_IRQ_PRIORITY`、`*_EVENT_CAPACITY` 宏已移除，改查 `resolved.json`。 |

升级基于[旧版公开示例](https://github.com/X-Gen-Lab/nexus-examples/tree/d98c8a52dd826b684aafbb17e7c43324095eb44e/recipes)的应用时，检查 `power/baremetal_stop_reference.h` 的生命周期类型、`control/` 下的差速驱动、升降轴、电驱和伺服轴，以及 `inference/inference_reference.c` 的推理调用。用固定的示例和平台提交[独立构建并复验](../guides/use-source-sdk.md)。

### 迁移电机与轴控制

1. 从旧版 `nx_*` 或示例本地 `mc_*` 迁移时，先固定输入和失败预期。按
   [接入指南](../guides/control-and-smart-devices.md)链接所需目标，从
   `nexus/control/` 引入对应头文件，移除应用内重复计算源码和私有包含路径。
2. 逐字段重建配置并重新编译。核对 Axis 的 `tracking_rate_per_s` 和 Motor 固定
   调制的 `minimum_duty`。`nx_motor_t` 增加了积分回算和输出时间历史，
   `nx_motor_offset_t` 末尾增加了 `double sum[3]`。按新类型重算容量和对齐，
   禁止按旧布局转换指针或恢复运行中的结构体快照。保留应用的标定身份、
   角度换算、有限授权、机械停机与恢复策略。
3. 旧代码若读取 `axis.adopted_at`，改为读取 `axis.output.adopted_at`，
   或使用本次返回的 `nx_axis_output_t`。新字段 `axis.accepted_at` 记录接纳，
   不能用来判断采用。每个 Drive 会话只指定一个不可重入的 inhibit 写入者，
   其他执行域将请求交给它。
4. 对照原场景复验限幅、量化电压、命令过期、丢样和停机排空。检查编译清单与
   链接映射，确认每项计算只保留一个实现。外部工程仍负责验证实际时序与负载。

### 已退出维护的组件

| 退出维护的范围 | 产品接入边界 |
| --- | --- |
| CMSIS-NN 与 LVGL 适配 | 直接选择并锁定上游。产品验证推理张量、算力和内存预算，管理界面执行者、显示缓冲和刷新结清。 |
| OV2640 与 WM8978 器件驱动 | 使用独立器件实现，按板卡重新验证控制线、数据线、时钟与缓冲。保留引脚冲突约束。 |

## 候选退出条件

在同一冻结树按[工程合同](../reference/contracts/engineering.md)复验行为与失败恢复、选中目标及资源预算、独立 SDK 消费和可重建性。将同配置的结构变化与退役范围分开比较。独立复审未关闭的阻断问题会阻止软件资格通过。[实板资格](../reference/platforms/qualification.md)与正式发行单独判定。
