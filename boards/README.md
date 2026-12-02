# 板级事实与接入

Board 描述精确 SoC 与 PCB 的连接条件：晶振、已审 route、初始电平、保留资源、
跳线与未知电气事实。它依赖所选的 [SoC 支持包](../soc/README.md)，不复制驱动
或厂商库，不创建产品任务。

| 当前包 | 精确型号与边界 |
|---|---|
| [梁山派](gd32f470_liangshan/README.md) | GD32F470ZGT6，PD7 指示灯与 USART0 |
| [GD32403Z-EVAL](gd32f403z_eval/README.md) | GD32F403ZET6，PF0 用户指示灯与 COM0 RS-232 串口 |
| [启明 V3.1](stm32f407_qiming_v31/README.md) | F407ZGT6；保留原手册身份 |
| [启明独立核心板](stm32f407zg_qiming_core/README.md) | F407ZGT6；选装条件独立声明 |
| [启明 V4.1](stm32f407zg_qiming_v41/README.md) | F407ZGT6；独立高配板与跳线身份 |
| [天空星青春版](stm32f407ve_sky_qingchun/README.md) | F407VET6；不推广到 VG 高配板 |
| [NUCLEO-F103RB](stm32f103rb_nucleo/README.md) | F103RBT6，默认选 HSI8，LD2 与 USART2 VCP 参考 |
| [STM3210C-EVAL MB784 C.1](stm3210c_eval_mb784_c01/README.md) | F107VCT6，HSE25／PLL72，DP83848CVV Clause 22 与 USART2 RS-232 |
| [STM32VLDISCOVERY MB913 C.02](stm32vldiscovery_mb913_c02/README.md) | STM32F100RBT6B，用户按键和双 LED |

各包具有独立来源和装配身份。Native
不是 PCB，测试事实位于 `tests/support/native/board/`，不进入生产板卡目录。

公开包通过 TOML 的 `board` 选择；私有 PCB 通过外部 `board_package` 选择。JSON
必须引用已维护的精确型号和路线，不能覆盖 Flash／RAM 或开放未实现模式。
有真实板级电源／复位时序时使用 C；纯接线包不需要空的 `board.c`。

GPIO、总线及外部器件 owner 分别管理状态，组件不能重复取得同一引脚。LCD／触摸
协议与板级背光、电源和恢复政策分开。原理图事实不证明器件实装、跳线位置、导通和
时序；未知 PCB 修订保持未知，实板 HIL 为 `not_executed`。

接入步骤见 [Board 指南](../docs/guides/board-porting.md)，模式见
[支持范围](../docs/reference/platforms/support.md)。

## 软件参考入口

| Board | 装配参考 | 范围 |
| --- | --- | --- |
| 启明 V3.1 | [中央参考](../tools/configure/assemblies/README.md)的 `qiming-*` | 裸机／FreeRTOS、空／GPIO／UART 与有限 DMA |
| 天空星青春版 | [中央参考](../tools/configure/assemblies/README.md)的 `sky-*` | 裸机／FreeRTOS、空／GPIO／UART |
| 独立核心板 | [就近参考](stm32f407zg_qiming_core/README.md#装配目录) | 显示、触摸、SRAM、RTC 与通信 |
| 独立 V4.1 | [就近参考](stm32f407zg_qiming_v41/README.md#装配目录) | 核心板领域及独立控制线、RS485、SDIO |
| STM3210C-EVAL MB784 C.1 | [Clause 22 装配](../tests/integration/assemblies/stm32f1_mdio/mb784-c01.toml)、[USART2 装配](../tests/integration/assemblies/stm32f1_uart_remap/mb784-c01.toml) | PHY 管理和 RS-232 软件参考 |
| STM32VLDISCOVERY MB913 C.02 | [GPIO 装配](../tests/integration/assemblies/stm32f1_vldiscovery/mb913-c02.toml) | PA0 输入和 PC8／PC9 输出 |

[唯一机器目录](../tools/configure/assemblies/catalogue.json)显式收录中央与板内
全部参考，路径相对仓库根。新增参考必须同步目录，由
`python -m tools.configure.matrix --check` 解析核对；不从文件存在推定执行资格。
中央音频参考使用单独的软件 Board，不能提升为上述 PCB 的已确认音频接线。
