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

UART、SPI 和 I²C 的 `nx_*_port_service` 直接返回分派结果。移除 `_checked` 后缀，检查返回值并继续观察请求结清。多段轮询 SPI 由 `nx_spi_transaction_transfer` 在访问硬件前校验描述符。缓存维护和内存保护分别按需[链接扩展](../reference/contracts/arch.md)。

以 [nexus-examples 固定版本](https://github.com/X-Gen-Lab/nexus-examples/tree/9f475ebc11fb6dfc6309372f1258ce5377360829/recipes) 为例，`recipes/power/baremetal_stop_reference.h` 应从 `nexus/platform/lifecycle.h` 引入 `nx_platform_start_result_t`。`recipes/control/` 下的 `differential_drive`、`lift_axis`、`motor_drive` 和 `servo_axis` 需接入独立控制库。`recipes/inference/inference_reference.c` 需直接调用上游推理接口。示例仓库尚未随本次变更迁移，升级后须独立复验。

| 退出维护的范围 | 产品接入边界 |
| --- | --- |
| 电机、轴及电驱控制库 | 独立控制库负责命令、调制、限幅与反馈，沿用[采样、编码器和 PWM 端口](../guides/control-and-smart-devices.md)。 |
| CMSIS-NN 与 LVGL 适配 | 直接选择并锁定上游。产品验证推理张量、算力和内存预算，管理界面执行者、显示缓冲和刷新结清。 |
| OV2640 与 WM8978 器件驱动 | 使用独立器件实现，按板卡重新验证控制线、数据线、时钟与缓冲。保留引脚冲突约束。 |

## 候选退出条件

在同一冻结树按[工程合同](../reference/contracts/engineering.md)复验行为与失败恢复、选中目标及资源预算、独立 SDK 消费和可重建性。将同配置的结构变化与退役范围分开比较。独立复审未关闭的阻断问题会阻止软件资格通过。[实板资格](../reference/platforms/qualification.md)与正式发行单独判定。
