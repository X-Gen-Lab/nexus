# GD32F405、F407、F425、F427、F450 和 F470

本包收录六份数据手册订购表中的 79 个精确料号。每个料号选择自己的封装引脚、
Flash 几何、主 SRAM 和可选 SRAM 域。编译宏、IRQ 编号、向量槽和 GCC 启动文件
由六个设备目录条目选择。主 SRAM 用于默认链接，可选 SRAM 和 TCM 独立计量。
1 MiB 器件的扇区布局采用 DBS=0 的复位配置，装配和启动代码不写选项字节。
详见 [SoC 事实](facts/soc.json) 和 [设备目录](facts/devices.json)。

| 已审裸机功能 | 范围 | 资源与运行条件 |
| --- | --- | --- |
| 系统时基 | 79 个料号 | 复位 IRC16M，TIMER1 的 32 位计数器分频至 1 MHz；溢出中断须在下一整圈前处理。 |
| GPIO 输出 | 79 个料号的 PA4；GD32F470ZGT6 的 PD7 | 按选择取得 GPIO bank 时钟，退出时恢复借用的管脚和原时钟状态。 |
| 内部 CRC | 79 个料号 | 32 位输入字，初值 0xffffffff，多项式 0x04c11db7。选择时编入 CRC SPL，运行时检查 AHB1 CRC 时钟。 |
| 芯片 UID | 79 个料号 | 96 位出厂标识从 0x1FFF7A10 读取。数字器件号或修订查询返回 `NX_ERROR_UNSUPPORTED`；勘误修订依据封装丝印。 |
| USART0 | GD32F470ZGT6 | PA9/PA10 AF7，8N1、中断发送、有界接收。排空完成以 TC 为准。 |

[生产消费工程](../../../tests/integration/assemblies/gd32f4xx_startup/)通过
`find_package(Nexus CONFIG REQUIRED)` 选择独立的 GPIO、GPIO 加串口或 CRC 加 UID
装配。生产构建使用锁定的 [Firmware Library 3.3.3](../../../vendors/gigadevice/gd32f4xx/)。
[外置参考包](../../../tests/integration/providers/declarative_gd32f470/)独立校验供应商锁，
与生产包共用 GPIO、USART 和时基的 C 实现。

各数据手册的封装表、参考手册章节和 53 项勘误处置见[资料审查](facts/references.json)。
实际板卡连线、示波器时序和 HIL 状态由[板卡目录](../../../boards/)单独记录。
