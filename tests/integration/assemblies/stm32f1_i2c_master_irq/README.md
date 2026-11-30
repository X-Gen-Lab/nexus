# STM32F103RB I2C1 中断主机

F103RB 使用 PB6/PB7 默认路线、HSI8 和标称 80 kHz。线路需要外部上拉，
使用单一主机和支持时钟拉伸的对端。EV/ER 同为优先级 0，IRQ 不调用 OS。

| 装配 | 接受的消息形状 |
| --- | --- |
| `f103rb-write.toml` | `irq-write-messages`，7 位写入，包括多条写消息。 |
| `f103rb-transfer.toml` | `irq-messages`，7 位写入、读取和写后读。写入可用重复 START 串接，读必须是最后一条消息。10 位地址支持单条读、单条写，以及同一端点的一写一读。 |
| `f103rb-dma-write.toml` | `dma-write-messages`，7 位地址、单条有界写消息，发送缓冲须位于 DMA 可读存储区。 |
| `f103rb-dma-read.toml` | `dma-read-messages`，7 位地址、单条 3～256 字节读消息，接收缓冲须位于 DMA 可写存储区。 |

这些模式共用 V1 请求引擎。写字节经 BTF 确认后计入完成前缀。10 位写后读
在最后一个写字节的 BTF 后发出重复 START，再发送带读方向的地址头。中断读在短
ADDR/ACK 和最后的 STOP/DATA 窗口按 ES096 以 GPIO 开漏驱动 SCL 为低，
回读确认后再切回复用。SCL 恢复或 START/STOP 异常由前台执行有界局部撤回，
未确认复位、SCL 归还及 IRQ 静默时仍保留请求和缓冲。已撤回本地所有者后可
归还缓冲，即使对端拉住总线。再次提交前以 `recover` 检查线路并恢复配置。

DMA 写入独占 DMA1 通道 6，与 USART2 DMA 接收冲突。在清除 ADDR 之前置位
DMAEN。DMA 完成后关闭请求，等待 BTF 再发出 STOP。前台确认 STOP 和本地
IRQ、DMA 通道撤回后归还缓冲。

DMA 读取独占 DMA1 通道 7，与 USART2 DMA 发送冲突。清除 ADDR 前开启
ACK、DMAEN、LAST，保持 POS 和 ITBUFEN 清零。DMA 的 EOT_1 使控制器
对末字节发送 NACK。确认 DMA 完成且计数归零后发出 STOP，再关闭 DMA 请求
并撤回通道。前台确认 STOP、主机释放和本地 IRQ 静默后公布完整接收字节数。
取消先关闭 ACK。撤回失败时继续保留请求和缓冲，恢复通过既有局部重置合同。

`f103rb-transfer.toml` 选装软件 PEC 和同一七位 endpoint 的静态绑定。
公共 SMBus 组件提供有界包校验，电气符合性、动态块长度和告警协议不在本装配范围。
四个装配都有 ARM 链接夹具。寄存器模型覆盖 10 位写后读的 1–3 字节窗口、
NACK、仲裁，以及 DMA 完成、BTF、STOP 和通道撤回的顺序。实际主机时序与 PCB
电气状态仍需测量。

[RM0008 Rev21 表 78、§26](https://www.st.com/resource/en/reference_manual/rm0008-stm32f101xx-stm32f102xx-stm32f103xx-and-stm32f107xx-advanced-armbased-32-bit-mcus-stmicroelectronics.pdf) · [ES096 Rev15 §2.4、§2.8](https://www.st.com/resource/en/errata_sheet/es096-stm32f101x8b-stm32f102x8b-and-stm32f103x8b-mediumdensity-device-errata-stmicroelectronics.pdf)
