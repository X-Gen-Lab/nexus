# STM32F103RB SPI2 中断从机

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

[RM0008 Rev21 §25.3](https://www.st.com/resource/en/reference_manual/rm0008-stm32f101xx-stm32f102xx-stm32f103xx-stm32f105xx-and-stm32f107xx-advanced-armbased-32bit-mcus-stmicroelectronics.pdf) · [ES096 Rev15 §2.10](https://www.st.com/resource/en/errata_sheet/es096-stm32f101x8b-stm32f102x8b-and-stm32f103x8b-mediumdensity-device-errata-stmicroelectronics.pdf)
