# STM32F103RB I2C1 中断主机

F103RB 使用 PB6/PB7 默认路线、HSI8 和标称 80 kHz。线路需要外部上拉，
使用单一主机和支持时钟拉伸的对端。EV/ER 同为优先级 0，IRQ 不调用 OS。

| 装配 | 接受的消息形状 |
| --- | --- |
| `f103rb-write.toml` | `irq-write-messages`，7 位写入，包括多条写消息。 |
| `f103rb-transfer.toml` | `irq-messages`，7 位写入、读取和写后读。写入可用重复 START 串接，读必须是最后一条消息。10 位地址支持单条读或写。 |

两种模式共用 V1 请求引擎。写字节经 BTF 确认后计入完成前缀。中断读在短
ADDR/ACK 和最后的 STOP/DATA 窗口按 ES096 以 GPIO 开漏驱动 SCL 为低，
回读确认后再切回复用。SCL 恢复或 START/STOP 异常由前台执行有界局部撤回，
未确认复位、SCL 归还及 IRQ 静默时仍保留请求和缓冲。已撤回本地所有者后可
归还缓冲，即使对端拉住总线。再次提交前以 `recover` 检查线路并恢复配置。

`f103rb-transfer.toml` 选装软件 PEC 和同一七位 endpoint 的静态绑定。
公共 SMBus 组件提供有界包校验，电气符合性、动态块长度和告警协议不在本装配范围。
两种装配有 ARM 链接夹具，寄存器模型覆盖短读、最终字节电气顺序、重复 START、
NACK、仲裁和失败隔离。实际主机时序与 PCB 电气状态仍需测量。

[RM0008 Rev21 §26](https://www.st.com/resource/en/reference_manual/rm0008-stm32f101xx-stm32f102xx-stm32f103xx-and-stm32f107xx-advanced-armbased-32-bit-mcus-stmicroelectronics.pdf) · [ES096 Rev15 §2.8](https://www.st.com/resource/en/errata_sheet/es096-stm32f101x8b-stm32f102x8b-and-stm32f103x8b-mediumdensity-device-errata-stmicroelectronics.pdf)
