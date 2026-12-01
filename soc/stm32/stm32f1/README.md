# STM32F1 软件参考

本包以 ST 的 STM32CubeF1 v1.8.7 配对为基础，按精确料号选取 CMSIS Device
头文件、启动向量、封装 pad 和链接内存。所有参考的实板状态为 `not_executed`。

| 料号 | 厂商分组 | Flash／SRAM | CPU 能力 |
| --- | --- | --- | --- |
| STM32F103C6T6A | x6 | 32／10 KiB | Cortex-M3 |
| STM32F103C8T6 | xB | 64／20 KiB | Cortex-M3 |
| STM32F103RBT6 | xB | 128／20 KiB | Cortex-M3 |
| STM32F103ZET6 | xE | 512／64 KiB | Cortex-M3 |
| STM32F103ZGT6 | xG | 1024／96 KiB | Cortex-M3、MPU v7 八区域 |

F100、F101、F102、F105 和 F107 的基础软件参考共用 Cortex-M3、HSI8、TIM2、
GPIO 和 USART2 IRQ。精确料号、外部 IRQ、内存、编译宏与授权路线分别取自
[器件事实](facts/soc.json)、[CMSIS 视图](facts/devices.json)和
[软件装配](../../../tests/integration/assemblies/stm32f1_family/README.md)。
额外外设能力按精确器件和模式单独接入。

| 目录 | 职责 |
| --- | --- |
| `facts/` | 订货号、封装、IRQ、时钟、板可选路线、手册及勘误 |
| `system/` | 官方启动入口、时钟切换、TIM2 单调时基、冷态取得和停止 |
| `drivers/` | 按选定模式编译的 C 驱动、静态实例、只读方法表 |
| `sdk/` | 私有 CMSIS Device 与 LL 头文件、锁定来源检查 |

板卡通过 [NUCLEO-F103RB](../../../boards/stm32f103rb_nucleo/README.md) 的
`board.json` 提供授权接线。配置工具解析 TOML，生成静态连接和强类型
factory。应用用相同的公共 Cortex-M、GPIO、UART 和 OS 接口消费装配。

HSI8 是名义复位输入。RB 的独立 MCO 软件参考允许 8 MHz 旁路输入、PLL72 和 CSS。
实际板卡须按 MB1136 修订核对焊桥。F105VC 和 F107VC 各有独立的 25 MHz 晶体
软件装配，名义 PLL2 40 MHz、HCLK 72 MHz、APB1 36 MHz 和 OTG 时钟 48 MHz。
高频档先确认时钟和 Flash 等待周期，再启动时基。关闭先切回 HSI，再撤回 PLL。
F101RB 的独立 8 MHz 晶体软件参考使用 PLL36。F102RB 的对应配置使用 PLL48，
APB1 为 24 MHz，OTG 门控保持关闭。
TIM2 为 16 位计数器。
1 MHz 计数时必须在 65.536 ms 内服务溢出，包含 IRQ 屏蔽与其它会
延迟服务的硬件作用。独占时基与 FreeRTOS CM3 的 SysTick 分开。
Flash-size 签名只用于容量检查。ES096 §2.2.2 的 DBGMCU 寄存器限制
使普通固件无法从零读数证明硅版本。

| 软件装配 | 可用接口与限制 |
| --- | --- |
| NUCLEO-F103RB 裸机和 FreeRTOS | PA5 逻辑输出，PA2／PA3 USART2 8N1 IRQ，字节或事件接收，显式停止和排空 |
| F103RB [FreeRTOS 浅睡眠](../../../tests/integration/assemblies/stm32f1_family/f103rb-freertos-tickless.toml) | HSE8 MCO／PLL72、1 MHz TIM2。选装 CC1 唤醒和 SysTick 相位恢复，每次 alarm 最多 65,535 µs；TIM2 回绕和其他中断可以提前唤醒。准入要求 CPU 至少 72 MHz、内核 tick 至多 1 kHz。深 STOP 另有裸机装配 |
| F103RB [USART2 单线半双工](../../../tests/integration/assemblies/stm32f1_uart_half_duplex/README.md) | HSI8、PA2 开漏、移交 TX/RX，外部上拉与产品仲裁 |
| F103RB [USART2 LIN](../../../tests/integration/assemblies/stm32f1_uart_lin/README.md) | HSI8、PA2／PA3、硬件 break 和事件接收、外部收发器 |
| F103RB [USART2 RTS/CTS](../../../tests/integration/assemblies/stm32f1_uart_flow/README.md) | HSI8、PA0／PA1 流控、PA2／PA3 数据，保留阻塞的发送与接收事件 |
| F103RB [USART2 IrDA SIR](../../../tests/integration/assemblies/stm32f1_uart_irda/README.md) | HSI8、PA2／PA3、普通功耗脉冲、10 ms 接收周转 |
| F103RB [USART2 同步主机](../../../tests/integration/assemblies/stm32f1_uart_sync/README.md) | PA2／PA3／PA4，独占 SPI1 资源，按配置控制 CK 极性和相位 |
| F103RB [USART2 Smartcard](../../../tests/integration/assemblies/stm32f1_uart_smartcard/README.md) | PA2 双向开漏和 PA4 连续时钟，每请求一个字符，卡的电源、复位和重试由产品管理 |
| F103RB [USART2 字接口](../../../tests/integration/assemblies/stm32f1_uart9n1/README.md) | HSI8、PA2／PA3、独立 9N1 IRQ 和 16 位字容器 |
| F103RB [USART2 IRQ 接收块](../../../tests/integration/assemblies/stm32f1_uart_ports/f103rb-irq-blocks.toml) | 调用者提供流块，按满块或已观测的 IDLE 发布。USART1 保留独立字节 IRQ |
| F103ZE [UART4 字节 IRQ](../../../tests/integration/assemblies/stm32f1_uart_ports/README.md#f103ze-uart4-软件接线参考) | HSI8、PC10／PC11、IRQ52，固定路由，可与 USART2 独立使用，受 ES0340 PC10／SDIO 排他约束 |
| F103ZE [UART4 7E2 事件 IRQ](../../../tests/integration/assemblies/stm32f1_uart_ports/f103ze-uart4-7e2.toml) | 同一路线，校验等待 RXNE，按 ES0340 §2.10.3 由对端协议安排分时收发。 |
| F103ZE [UART4 有限 DMA](../../../tests/integration/assemblies/stm32f1_uart_ports/README.md#uart4-有限-dma) | HSI8、8N1，DMA2 通道 5 发送及通道 3 接收均可独立选择或组成双工，与 SDIO 排他 |
| F103ZE [UART5 字节 IRQ](../../../tests/integration/assemblies/stm32f1_uart_ports/README.md#f103ze-uart5-软件接线参考) | HSI8、PC12／PD2、IRQ53。独立取得两组 GPIO，PC12 和 PD2 与 SDIO 排他 |
| F103ZE [UART5 7E2](../../../tests/integration/assemblies/stm32f1_uart_ports/f103ze-uart5-7e2.toml) | 按 RXNE 确认校验结果，USART2 使用独立的 8N1 字节 IRQ |
| C6／ZE／ZG 裸机软件参考 | HSI8、GPIO 输出与 USART2 IRQ。ZE 和 ZG 的独立 Flash 装配另列 |
| F103C8 裸机软件参考 | GPIO 输出、PA0 上拉输入、USART2 IRQ、硬件 CRC32 字与 96 位 UID |
| F103RB 有限 DMA TX | DMA1 通道 7 送出有限 TX，RX 仍走 IRQ。先排空通道与 IRQ，再等 USART 真实 TC 结算 |
| F103RB [RS485 组合](../../../tests/integration/assemblies/rs485_assembly/README.md) | USART2 有限 DMA TX、IRQ RX 与 PA5 显式 DE，复用 F4 公共适配器和消费者 |
| F103RB [有限 DMA RX](../../../tests/integration/assemblies/stm32f1_uart_rx_dma/README.md) | PA3、DMA1 通道 6、调用者持有流块。按已观测 IDLE、满块或显式停止结算 |
| F103RB [循环 DMA RX](../../../tests/integration/assemblies/stm32f1_uart_rx_dma/f103rb-rx-circular.toml) | 同一 RX 路线，私有 64 B DMA 缓冲、32 B 固定发布块。相位异常、串口错误或流块耗尽时停止并记录间断 |
| F103RB [USART2 有限 DMA 同时收发](../../../tests/integration/assemblies/stm32f1_uart_rx_dma/f103rb-duplex.toml) | HSI8、PA2/PA3、8N1；通道 7 有限 TX 与通道 6 流式块 RX 独立结算，USART2 与引脚共同撤回 |
| F103C6T6A、F100RBT6B [Flash 装配](../../../tests/integration/assemblies/stm32f1_flash/README.md) | 分别为 32 KiB 和 128 KiB 单 Bank。复用已审查的 1 KiB 页擦除、2 B 编程以及延迟 BSY 处理。用板级配置声明编程电压 |
| F103RB 独立 [Flash 装配](../../../tests/integration/assemblies/stm32f1_flash/README.md) | 1 KiB 页，2 B 编程，显式板级编程电压，有界轮询及失败后的排空与重锁 |
| F103ZE 独立 [Flash 装配](../../../tests/integration/assemblies/stm32f1_flash/README.md) | 512 KiB 单 Bank，2 KiB 页，2 B 编程 |
| F103ZG 独立 [Flash 装配](../../../tests/integration/assemblies/stm32f1_flash/README.md) | 两个 512 KiB Bank，2 KiB 页，单次写入或擦除限于一个物理 Bank |
| F105VC／F107VC [Flash 装配](../../../tests/integration/assemblies/stm32f1_flash/README.md) | 保留只读配置。显式供电配置可对预擦存储编程半字并恢复，2 KiB 页擦除暂未开放 |
| F103RB 独立 [IWDG 装配](../../../tests/integration/assemblies/stm32f1_watchdog/README.md) | 先确认 LSI 与寄存器同步。发出启动密钥后保留喂狗与关闭责任，直到复位 |
| F103RB [SPI1／SPI2 双控制器](../../../tests/integration/assemblies/stm32f1_spi_dual/README.md) | 两条默认引脚路线，独立片选与轮询事务 |
| F103RB [组合总线](../../../tests/integration/assemblies/stm32f1_buses/README.md) | HSI8，SPI2 短轮询、8／16 位事务，I²C1 七位 80 kHz 轮询和 repeated START |
| F103RB [SPI2 中断主机](../../../tests/integration/assemblies/stm32f1_buses/f103rb-spi-irq.toml) | PB12 软件片选，1 MHz、8 位有限异步全双工，IRQ 逐字节推进并显式排空 |
| F103RB [SPI2 中断从机](../../../tests/integration/assemblies/stm32f1_spi_frames/README.md) | PB12 硬件 NSS，100 kHz 外部主机驱动，Motorola 双线 8／16 位有限 IRQ 字传输 |
| F103RB [SPI2 单线主机](../../../tests/integration/assemblies/stm32f1_spi_frames/README.md#单线主机发送) | PB13 SCK、PB15 数据、PB12 硬件 NSS，8／16 位有限 IRQ 发送 |
| F103RB [SPI2 CRC 主机](../../../tests/integration/assemblies/stm32f1_spi_frames/README.md#双线主机-crc) | 62.5 kHz 标称，Motorola 双线 8 位，中断推进，单独验证硬件 CRC 尾字 |
| F103RB [I²C1 7 位与 10 位端点](../../../tests/integration/assemblies/stm32f1_i2c_10bit/f103rb-i2c-10bit.toml) | HSI8，PB6/PB7，80 kHz。两种地址共用一个控制器和有界轮询事务 |
| F103RB [I²C1 独占恢复](../../../tests/integration/assemblies/stm32f1_i2c_10bit/f103rb-i2c-recovery.toml) | 产品声明单控制器开漏拓扑和外部上拉，显式调用恢复时按 ES096 核对总线边沿及复用撤回 |
| F103RB [I²C1 中断主机](../../../tests/integration/assemblies/stm32f1_i2c_master_irq/README.md) | HSI8，PB6/PB7，80 kHz。7 位和 10 位写入、读取和写后读，可选七位包 PEC |
| F103RB [ADC1](../../../tests/integration/assemblies/stm32f1_adc/README.md) | PA0、4 MHz ADC 时钟，校准后的规则单次 12 位采样 |
| F103RB [ADC1 内部通道](../../../tests/integration/assemblies/stm32f1_adc/README.md) | 通道 16／17 返回温度传感器与 VREFINT 原始计数，按产品要求校准 |
| F103RB [ADC1 定时 DMA 单次采样](../../../tests/integration/assemblies/stm32f1_adc/README.md) | 两个独立装配分别占用 TIM3 TRGO 或 TIM1 CC1。PA0、DMA1 通道 1，每次一个样本，任务确认资源撤回 |
| F103RB [ADC1 循环 DMA](../../../tests/integration/assemblies/stm32f1_adc/README.md#周期采集) | HSI8、PA0／PA1、TIM3 周期触发。DMA1 通道 1 写私有双半区，每次发布八个完整扫描到应用流 |
| F103RB [ADC1 注入组](../../../tests/integration/assemblies/stm32f1_adc/README.md#软件触发注入组) | HSI8、PA0／PA1，以同步 ADC 接口完成独立的两项软件触发注入组 |
| F103ZE [双 ADC 同步扫描](../../../tests/integration/assemblies/stm32f1_adc/README.md#stm32f103zet6-双-adc-常规同步模式) | PA1／PA2、4 MHz ADC 时钟、两路同时触发，DMA1 通道 1 取得一次打包结果 |
| F103RB [TIM3](../../../tests/integration/assemblies/stm32f1_pwm/README.md) | PA6、CH1、8 MHz 定时器，边沿对齐 PWM 和明确的停止电平 |
| F103RB [TIM3 双通道同步更新](../../../tests/integration/assemblies/stm32f1_pwm/README.md#tim3-双通道同步更新) | PA6／PA7、CH1／CH2 共享周期和更新事件。成组更新保障影子寄存器一致性，停止时两引脚回到低电平。 |
| F103RB [TIM3 单脉冲](../../../tests/integration/assemblies/stm32f1_timer_pulse/README.md) | PA6／CH1，1 MHz，OPM 硬件回卷与低电平撤回 |
| F103RB [TIM1 有限 DMA 序列](../../../tests/integration/assemblies/timer_waveform_assembly/f103rb-sequence.toml) | PA8／CH1，1 MHz，DMA1 通道 5 写入六个半字组成的原生行。DMA 撤回后观察两次更新，再把 PA8 切换为低电平并释放借用。实际负载下的 DMA 时限待实板测量。 |
| F100RB [TIM15／16／17](../../../tests/integration/assemblies/stm32f1_pwm/README.md) | PA2／PB8／PB9，三路独立固定 PWM，显式停止电平 |
| F100RB [HDMI-CEC](../../../tests/integration/assemblies/stm32f1_cec/README.md) | HSI8、PB8 开漏、IRQ 42，静态工厂提供标准原始帧接口，由 Platform 启停 |
| F100RB [STM32VLDISCOVERY MB913 C.02](../../../boards/stm32vldiscovery_mb913_c02/README.md) | HSI8、PA0 用户按键、PC8 和 PC9 LED |
| F103RB [TIM4 捕获](../../../tests/integration/assemblies/stm32f1_timer_capture/README.md) | PB6、CH1 上升沿，1 MHz 计数，调用者提供事件存储，EXTI6 辅助识别损失 |
| F103RB [TIM3 正交编码器](../../../tests/integration/assemblies/stm32f1_encoder/README.md) | PA6／PA7，x4 或 x2 A／B、16 位模计数，独立相位滤波，停止保留计数 |
| F103RB [TIM1 互补 PWM](../../../tests/integration/assemblies/stm32f1_advanced_pwm/README.md) | PA8／PB13，PB12 低有效硬件刹车，独立恢复和重新启动 |
| F103RB [PWM/ADC 同步采样](../../../tests/integration/assemblies/stm32f1_pwm_adc/README.md) | TIM1 CH1 或 CH1～3 互补输出，均有硬件刹车。CC4 触发单路 ADC1 注入转换，每个窗口采一个样本 |
| F103ZE [TIM8 互补 PWM](../../../tests/integration/assemblies/stm32f1_advanced_pwm/README.md#stm32f103ze-tim8) | PC6／PA7，PA6 低有效硬件刹车，独立恢复和重新启动 |
| F103RB [按键 EXTI](../../../tests/integration/assemblies/stm32f1_exti/README.md) | B1 PC13 的独立软件装配，原始电平与边沿事件 |
| F103RB [STOP 唤醒](../../../tests/integration/assemblies/stm32f1_stop/README.md) | 裸机 HSI8、PC13 下降沿，进入前排空旧期限，唤醒后重建时基 |
| F103RB [PA0 Standby](../../../tests/integration/assemblies/stm32f1_standby/README.md) | 可选裸机 HSI8，完全停机后由 PA0 硬件唤醒并重新启动，独立报告复位原因与 SBF／WUF |
| F103RB [PVD](../../../tests/integration/assemblies/stm32f1_pvd/README.md) | 选定阈值编码，轮询电平或 EXTI16／IRQ1 运行事件，启动与关闭管理 PWR 门控 |
| F103RB [ThreadX 软件参考](../../../tests/integration/kernels/os_threadx_runtime/README.md) | Cortex-M3 soft-float，HSI8，1 kHz SysTick 和 BASEPRI |
| F103RB [窗口看门狗](../../../tests/integration/assemblies/stm32f1_window_watchdog/README.md) | HSI8，应用显式激活和刷新，保持不可逆启动责任 |
| F103RB [WWDG 提前告警](../../../tests/integration/assemblies/stm32f1_wwdg_early_warning/README.md) | 显式授权 BKP_DR1，IRQ 记录告警标记，复位后分别读取标记与 RCC 原因 |
| F103RB [首故障记录](../../../tests/integration/assemblies/stm32f1_fault/README.md) | 裸机按需链接，调用方提供 SRAM，采样 Cortex‑M3 故障寄存器及可选的受审基本栈帧，复用通用记录格式 |
| F103RB [偏移镜像交接](../../../tests/integration/assemblies/stm32f1_handoff/README.md) | 可选 Boot 目标，实际 Platform 排空、掩码交接及偏移应用的 ARM／SDK 双镜像验证 |
| F103RB [USB FS PMA Device](../../../tests/integration/assemblies/stm32f1_pma_device/README.md) | HSE72 裸机自供电参考，独立 VBUS／D+ 上拉，64 B EP0 IN／OUT，LP20 与 USB／CAN 共用 PMA 排他 |
| F103RB [USB FS PMA EP1 Bulk](../../../tests/integration/assemblies/stm32f1_pma_device/README.md#f103rb-ep1-装配) | 显式启用 EP1 IN／OUT，方向独立各持有一包，64 B，复用 EP0 与共用 PMA 排他 |
| F103RB [USB FS PMA EP1 Interrupt](../../../tests/integration/assemblies/stm32f1_pma_device/README.md#f103rb-ep1-装配) | 显式选择 64 B 中断端点，复用 EP1 单包所有权与 EP0 |
| F103RB [ST USB Device Core](../../../tests/integration/assemblies/stm32f1_pma_device/README.md#可选-st-device-core) | 按需选编 ST Core 与 EP1 Bulk 回显。PMA 装配处理 USB 总线挂起和恢复 |
| F103RB [ST CDC ACM](../../../tests/integration/assemblies/stm32f1_pma_device/README.md#f103rb-cdc-acm) | EP1 Bulk IN／OUT、EP2 Interrupt IN 8 B，复用锁定类的静态存储与 SerialState 分包 |
| F102RB [USB FS PMA Device](../../../tests/integration/assemblies/stm32f1_pma_device/README.md) | HSE8 晶体、PLL48、APB1 24 MHz，裸机自供电，独立 LP20 与 USB PMA。64 B EP0 IN／OUT，可选 EP1 Bulk 或 Interrupt，以及 ST Core Bulk 回显 |
| F103RB [CAN1 静默内回环](../../../tests/integration/assemblies/stm32f1_can/README.md) | 裸机、HSI8、名义 500 kbit/s，单邮箱有限发送，默认 FIFO0 接收，可选 14 个过滤器银行与双 FIFO 轮询 |
| F105VC／F107VC [双 bxCAN 内回环](../../../tests/integration/assemblies/stm32f1_can_connectivity/README.md) | HSI8 裸机，CAN1／CAN2 各自中断与 FIFO，共用由 Platform 关闭的过滤域，未选择外部总线 |
| F105VC／F107VC [OTG FS Device](../../../tests/integration/assemblies/stm32f1_connectivity_dwc/README.md) | HSE25／PLL72，OTG 48 MHz，PA9 感知 VBUS，PIO EP0 和可选 EP1 Bulk 或 Interrupt IN／OUT |
| F105VC／F107VC [OTG FS 等时 IN](../../../tests/integration/assemblies/stm32f1_connectivity_dwc/README.md) | 独立 EP1 等时 IN 与 EP0 双向。一帧一次 PIO 发送，复用 DWC 的完成和撤回机制 |
| F105VC／F107VC [OTG FS 通知端点](../../../tests/integration/assemblies/stm32f1_connectivity_dwc/README.md) | EP1 Bulk IN／OUT 加 EP2 Interrupt IN，通知使用独立 TX FIFO |
| F107VC [ST CDC ACM](../../../tests/integration/assemblies/stm32f1_connectivity_dwc/README.md#f107vc-st-cdc-acm-软件参考) | 静态类实例、线编码控制、USB 回显和整包 ZLP |
| F105VC／F107VC [USB FS 等时 IN](../../../tests/integration/assemblies/stm32f1_connectivity_dwc/README.md) | 固定 B-device，EP0 双向、EP1 每帧一个包，提交失败与取消沿用端点撤回合同 |
| F105VC／F107VC [USB FS Host](../../../tests/integration/assemblies/stm32f1_connectivity_host/README.md) | 独立外部保护 VBUS、48 MHz USB、单 Full-Speed EP0 控制管道，显式取消与停机 |
| F107VC [USB FS Bulk Host](../../../tests/integration/assemblies/stm32f1_connectivity_host/README.md#stm32f107vc-的有限-bulk-软件参考) | 静态 EP0 和 Bulk OUT／IN 视图，单物理通道，一次提交一个包 |
| F107VC [ST Host Core Bulk 类](../../../tests/integration/assemblies/stm32f1_connectivity_host/README.md#stm32f107vc-的-st-host-core-bulk-类参考) | 官方枚举和静态 vendor Bulk 回显，复用四个逻辑 pipe 与单物理通道 |
| F107VC [Clause 22 PHY 管理](../../../tests/integration/assemblies/stm32f1_mdio/f107vc.toml) | PC1 MDC、PA2 MDIO，HCLK／42，有限任务态读写。独占 MAC 管理时钟，外部 PHY 与上拉由板卡提供 |
| F107VC [MB784 C.1](../../../boards/stm3210c_eval_mb784_c01/README.md) | STM3210C-EVAL 的 DP83848CVV 管理接线、X1 与跳线条件 |
| F107VC [MB784 USART2 重映射](../../../tests/integration/assemblies/stm32f1_uart_remap/README.md) | PD5／PD6，经板载 RS-232 收发器，关闭归还 AFIO 字段 |
| F107VC [MII 原始以太网](../../../tests/integration/assemblies/stm32f1_eth_mii/README.md) | MB784 C.1 外部 X1，普通描述符、全双工 10/100 Mb/s，复位确认借用撤回 |
| F107VC [MII VLAN](../../../tests/integration/assemblies/stm32f1_eth_mii/f107vc-vlan.toml) | MB784 C.1 外部 X1，四字描述符与单个带内 C-tag，RX 借用保留 TCI 和时间。可选 TX IPv4 首部校验和用于无标签帧 |
| F107VC [MII 多片发送与 PTP](../../../tests/integration/assemblies/stm32f1_eth_mii/README.md) | 发送最多四片，接收使用连续缓冲。PTP 配置使用四字顺序环，捕获 MAC 时钟域的收发时间戳 |
| F107VC [RMII 原始以太网](../../../tests/integration/assemblies/stm32f1_eth_mii/README.md) | MB784 C.1 选择 U2 或 PA8／PLL3 提供 50 MHz，复用同一普通描述符实现和复位撤回顺序 |
| F103RB [RTC 接管](../../../tests/integration/assemblies/stm32f1_rtc/README.md) | 只读取由外部预先配置的 LSE RTC 的备份字，与 PVD 装配互斥 |
| F103RB [RTC 首次初始化](../../../tests/integration/assemblies/stm32f1_rtc/README.md#首次初始化) | 显式选择空备份域和 LSE32768，配置标称一秒分频并保留计数与备份字 |
| F103RB [私有 RTC 闹钟探针](../../../tests/integration/assemblies/stm32f1_rtc/README.md#私有原始计数闹钟) | 保留 LSE，原始比较器，EXTI17，专用 IRQ 与前台排空 |
| F103RB [CAN1 外部载板软件参考](../../../tests/integration/assemblies/stm32f1_can_normal/README.md) | 裸机、HSE72，SN65HVD230DR，500 kbit/s，TX/RX 轮询和显式收发器停机 |
| STM3210E-EVAL MB672 D06 [FSMC SRAM 装配](../../../tests/integration/assemblies/stm32f1_fsmc/README.md) | F103ZG 的 NE3，独占 1 MiB CPU 窗口与安全回收 |
| STM3210E-EVAL MB672 D06 [FSMC NAND 只读](../../../tests/integration/assemblies/stm32f1_fsmc/zg-nand-read.toml) | NAND512W3A2DN6E 与 JP7 接到 PD6。Bank2 提供 512 B 页及 16 B OOB 的有限读取 |
| STM3210E-EVAL MB672 D06 [CN16 并口装配](../../../tests/integration/assemblies/stm32f1_fsmc/README.md#cn16-8080-16) | F103ZG 的 NE4 和 A0，16 位命令与数据端口，复用 FSMC 生命周期 |
| F103RB [SPI2 有限 DMA](../../../tests/integration/assemblies/stm32f1_spi_dma/f103rb-spi-dma.toml) | HSI8，8 位模式 0，1 MHz。DMA1 通道 5 TX 和通道 4 RX，处理完成后排空并撤销片选 |
| F103RB [SPI2 分段 DMA](../../../tests/integration/assemblies/stm32f1_spi_dma/f103rb-spi-dma-transaction.toml) | 同一硬件所有者和速率，选配强类型 8／16 位事务。DMA 和完成均以帧计数，完整事务保持一次片选，返回后可复用缓冲 |
| F103RB [I2C1 Target](../../../tests/integration/assemblies/stm32f1_i2c_target/README.md) | PB6／PB7，HSI8、80 kHz，按需选择接收、发送或同地址重复 START 写后读 |
| F100RB／F103ZE／F103ZG [DAC 直接输出](../../../tests/integration/assemblies/stm32f1_dac/README.md) | PA4 DAC1，F103ZE 另可独占 PA5 DAC2。支持 8 位及两种 12 位数字格式 |
| F103ZE [DAC1 定时触发](../../../tests/integration/assemblies/stm32f1_dac/README.md#f103ze-tim6-单次触发) | PA4，12 位右对齐。TIM6 Update TRGO 触发单次数字更新，下一次写入前确认完成 |
| F103ZE [DAC1 有限 DMA](../../../tests/integration/assemblies/stm32f1_dac/README.md#f103ze-tim6-有限-dma) | PA4，12 位右对齐。TIM6 Update TRGO 与 DMA2 通道 3，末帧由独立的定时更新确认 |
| F103ZE [SDIO 存储](../../../tests/integration/assemblies/stm32f1_sdio/README.md) | HSI8，单线读 SDHC／SDXC，选定单线或四线 SDHC 写入，四线可分别选择 DMA2 通道 4 读或写，数据完成可启用 SDIO IRQ49。一位 eMMC 5.0 软件参考提供用户区单扇区只读 |
| F103ZE [SDIO 功能卡](../../../tests/integration/assemblies/stm32f1_sdio_io/README.md) | HSI8，一位纯 SD I/O 卡的 CMD52 控制。CMD53 可选字节或有限块轮询，512 B 单块读取可选择 DMA2 通道 4 和 SDIO IRQ49。装配以 `max_blocks` 限定同一条命令的块数 |
| F103ZE [I2S2 主发送](../../../tests/integration/assemblies/stm32f1_i2s2/README.md) | HSI8、Philips 双声道 16 位、单块 DMA1 Channel 5，名义帧率可精确查询 |
| F103ZE [I2S3 主发送](../../../tests/integration/assemblies/stm32f1_i2s2/README.md#finite-i2s3-master-tx) | 共用有限发送引擎，PA15／PB3／PB5、DMA2 通道 2，板级显式采用 SWD-only |
| F103ZE [I2S3 连续主发送](../../../tests/integration/assemblies/stm32f1_i2s2/f103ze-i2s3-tx-blocks.toml) | DMA2 通道 2 循环使用两个 64 B 半区。应用提供三个流槽，欠载、错相或期限用尽后有界退出 |
| F103ZE [I2S2 主接收](../../../tests/integration/assemblies/stm32f1_i2s2/README.md#finite-master-rx) | HSI8、Philips 双声道，16 位样本、32 位线槽，单块 DMA1 通道 4，名义采样率 25,000/3 Hz |
| F103ZE [I2S2 连续主接收](../../../tests/integration/assemblies/stm32f1_i2s2/README.md#staged-master-rx-blocks) | 同一线格式和 DMA1 通道 4，循环采样到两个 64 字节私有半区，经 DMA 相位验证后复制到调用者缓冲 |

x6／xB 的 IRQ 槽数为 43，xE／xG 为 60。链接验证单独校验官方向量保留项与 BootRAM 尾部。
具体模式以装配和能力矩阵为准。

USART2 线模式共用一个驱动。CMake 从解析生成的控制器记录读取所选协议并限定
编译范围。普通字节 IRQ 装配无需读取线模式记录。

官方源码准备复用两个已有组织子模块。应用可使用源码或显式导出的 F1
Source SDK，并为每个 Board／后端建立独立构建目录。软件参考与命令见
[独立消费者](../../../tests/integration/assemblies/stm32f1_family/README.md)。
