# STM32F103RB SPI2 中断帧

## 双线从机

两种裸机装配使用 HSI8、SPI2 和 PB12 至 PB15。外部主机驱动 PB12 硬件 NSS、
PB13 SCK 和 PB15 MOSI，从机通过 PB14 MISO 返回数据。主机在请求受理后拉低
NSS，在一次持续选通内传输请求的全部字，下一次受理后才发起下一次选通。从机按
Motorola 双线格式处理 8 位或 16 位字。两种参考允许 100 kHz 外部时钟，声明从
IRQ 到数据访问的 25 µs 延迟预算，IRQ 优先级为 5。

IRQ 在 TXE 时装入下一字，在 RXNE 时计入已接收前缀。正常完成要求 NSS 回到
高电平、最后一字已接收、TXE 有效和 BSY 清零。超出缓冲范围时报告溢出，硬件
OVR 记录 I/O 错误。取消和超时关闭中断源，线缆或 IRQ 未确认释放时保留缓冲。
恢复或冷关闭只重置本地 SPI2。应用管理外部主机的重新连接和后续提交。

两个装配使用有限 IRQ 传输和硬件 NSS，CRC 与 DMA 请求保持关闭。实板电气和中断
延迟尚待测量。寄存器模型覆盖收发与资源撤回，ARM 消费者构建验证精确装配的链接。

[RM0008 Rev21 §25.3](https://www.st.com.cn/resource/en/reference_manual/rm0008-stm32f101xx-stm32f102xx-stm32f103xx-stm32f105xx-and-stm32f107xx-advanced-armbased-32bit-mcus-stmicroelectronics.pdf) · [ES096 Rev15 §2.10](https://www.st.com/resource/en/errata_sheet/es096-stm32f101x8b-stm32f102x8b-and-stm32f103x8b-mediumdensity-device-limitations-stmicroelectronics.pdf)

## 单线主机发送

`f103rb-spi2-master-16.toml` 选择 PB13 SCK、PB15 单线输出和 PB12 硬件 NSS，
保留 PB14 的原有配置。HSI8 经 128 分频得到标称 62.5 kHz，允许 8 位或 16 位
Motorola 字。连接只接收的对端，在 PB12 配置外部上拉，并声明 IRQ 服务预算。

通过 typed factory 获取帧接口，以非空 TX、空 RX 提交有限请求。驱动先配置单线
输出方向与硬件 NSS，再由 IRQ 逐字写入。停止加载后先观察 TXE，再等待 BSY 清零，
关闭 SPI 后确认 NSS 为高并撤回 IRQ，才归还缓冲。取消返回已排空的前缀字数。
I²C2 启用或 USART3 输出同步时钟时无法取得该路线。CRC、DMA 和单线接收留在
独立模式范围。实板的时序和接线仍待测量。
[RM0008 Rev21 §25.3](https://www.st.com.cn/resource/en/reference_manual/rm0008-stm32f101xx-stm32f102xx-stm32f103xx-stm32f105xx-and-stm32f107xx-advanced-armbased-32-bit-mcus-stmicroelectronics.pdf) · [ES096 Rev15 §§2.3.5–2.3.6](https://www.st.com/resource/en/errata_sheet/es096-stm32f101x8b-stm32f102x8b-and-stm32f103x8b-mediumdensity-device-limitations-stmicroelectronics.pdf)

## 双线主机 CRC

`f103rb-spi2-master-crc8.toml` 选择 PB13 SCK、PB14 MISO、PB15 MOSI 和
PB12 硬件 NSS。名义时钟为 62.5 kHz。对端按 Motorola 8 位和多项式 `0x07`
交换相同数量的负载字节，再交换一个硬件 CRC 字节。配置选择 CPOL/CPHA 和位序，
同一 NSS 选通包含负载与 CRC。两端需在每次新选通前重新同步 CRC 计算。

IRQ 写入最后一个负载字节后立即置位 CRCNEXT。成功要求接收 CRC 尾字、硬件未报告
CRC 错误、TXE 置位且 BSY 清零，随后关闭 SPI 并确认 NSS 和 IRQ 已撤回。计数只包含
负载。错误、取消或超时返回零个已验证字节，应用丢弃已经写入缓冲的未验证数据。

装配独占 DMA1 通道 4 和 5，以避开 ES096 §2.10.2 记录的同通道并发条件。SPI DMA
请求保持关闭，IRQ 和服务都检查通道状态。产品需配置 PB12 外部上拉和兼容的对端。
实板互通、IRQ 预算与电气时序等待测量。
[RM0008 Rev21 §§25.3.6–25.3.8](https://www.st.com.cn/resource/en/reference_manual/rm0008-stm32f101xx-stm32f102xx-stm32f103xx-stm32f105xx-and-stm32f107xx-advanced-armbased-32-bit-mcus-stmicroelectronics.pdf) · [ES096 Rev15 §2.10.2](https://www.st.com/resource/en/errata_sheet/es096-stm32f101x8b-stm32f102x8b-and-stm32f103x8b-mediumdensity-device-limitations-stmicroelectronics.pdf)
