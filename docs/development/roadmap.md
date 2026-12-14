---
id: development.roadmap
type: reference
audience: maintainer
source_language: zh_CN
---

(development.roadmap)=
# Nexus 1.0.0 架构候选

本轮优先稳定[平台基础机制](../explanation/platform-architecture.md)，暂停扩充 MCU、内核和中间件。自主管理平台提供启动与设备装配，托管平台复用厂商启动链和内核，纯 CPU 使用者可独立选择 [Runtime](../guides/cpu-runtime.md)。生产支持按[精确料号、板卡与模式](../reference/platforms/support.md)核对。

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

升级基于[旧版公开示例](https://github.com/X-Gen-Lab/nexus-examples/tree/d98c8a52dd826b684aafbb17e7c43324095eb44e/recipes)的应用时，检查 `power/baremetal_stop_reference.h` 的生命周期类型、`control/` 下的差速驱动、升降轴、电驱和伺服轴，以及 `inference/inference_reference.c` 的推理调用。按下表迁移，再用固定的示例和平台提交[独立构建并复验](../guides/use-source-sdk.md)。

| 退出维护的范围 | 产品接入边界 |
| --- | --- |
| 电机、轴及电驱控制库 | 独立控制库负责命令、调制、限幅与反馈，沿用[采样、编码器和 PWM 端口](../guides/control-and-smart-devices.md)。 |
| CMSIS-NN 与 LVGL 适配 | 直接选择并锁定上游。产品验证推理张量、算力和内存预算，管理界面执行者、显示缓冲和刷新结清。 |
| OV2640 与 WM8978 器件驱动 | 使用独立器件实现，按板卡重新验证控制线、数据线、时钟与缓冲。保留引脚冲突约束。 |

## 候选退出条件

在同一冻结树按[工程合同](../reference/contracts/engineering.md)复验行为与失败恢复、选中目标及资源预算、独立 SDK 消费和可重建性。将同配置的结构变化与退役范围分开比较。独立复审未关闭的阻断问题会阻止软件资格通过。[实板资格](../reference/platforms/qualification.md)与正式发行单独判定。
