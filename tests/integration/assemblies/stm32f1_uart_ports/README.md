# STM32F103 异步串口 IRQ 软件参考

NUCLEO-F103RB 装配同时选择 USART1 和 USART2。USART1 使用 APB2、IRQ37、
PA9/D8 发送与 PA10/D2 接收，外接 3.3 V 串口。USART2 使用 APB1、
IRQ38 和 PA2/PA3，并可连接板上的 ST-LINK VCP。该参考固定 HSI8，两个
端口使用独立的接收存储、IRQ 和时钟门控。

两个端口复用同一字节 IRQ 引擎。USART1 采用 8N1，可配置字节或事件接收；
本次不提供它的 DMA、9 位和线路协议。USART1 默认路由只读取自身 AFIO
重映射位。停止一方保留另一方的请求与 GPIO 供电，平台关闭时按相反顺序归还
GPIO 配置与时钟。实板连线、速率误差和时序仍需验证。

## USART3 软件接线参考

`f103rb-usart3.toml` 使用同一测试程序运行 USART3 与 USART2。USART3 由 APB1
驱动，IRQ39，PB10 为 TX、PB11 为 RX，使用默认 AFIO 路由和外部 3.3 V 串口。
USART3 独立取得 GPIOB，停止后恢复原 pin 配置。USART2 继续持有独立的
GPIOA、IRQ38 和 APB1 门控。软件用例选择 HSI8 和 8N1。

选定的是异步字节 IRQ 模式。ES096 §2.3.5 中的 USART3 同步 CK 涉及 PB12 与
SPI2 NSS，本装配不配置该引脚和线路模式。外部串口电气连接、波特率误差及
实际接收仍待硬件验证。

## F103ZE UART4 软件接线参考

`f103ze-uart4.toml` 复用同一应用装配 UART4 和 USART2。UART4 固定由 APB1
驱动，IRQ52，PC10 为 TX、PC11 为 RX，接外部 3.3 V 串口。固定路由没有
AFIO 重映射位。两个端口具有独立 IRQ、GPIO 和静态接收存储。

参考选择 HSI8、57,600 Bd、8N1 和字节 IRQ。ES0340 §2.3.8 说明 UART4_TX 与
SDIO_D2 在一位总线模式也有冲突。配置要求 UART4 和 SDIO 独占 PC10。实板
接线、电气与实际波特率尚未验证。

`f103ze-uart4-7e2.toml` 使用同一连线和波特率，启用七位数据、偶校验、两位停止和
事件接收。按 ES0340 Rev17 §2.10.1，驱动关闭独立 PE 中断，等 RXNE 置位后
读取数据并交付校验事件。按 §2.10.3，由对端协议安排分时收发，保障校验结果可信。
若在发送推进前观察到 PE 先于 RXNE，驱动撤回后续 DR 写入并排空已提交的字节。

### UART4 有限 DMA

同一路线支持 HSI8、8N1 的有限发送、接收和同时收发。`dma-tx` 保留 IRQ
接收并经 DMA2 通道 5 发送，结算等待 UART4 的 TC。`rx-dma-idle` 或 `dma-duplex`
由 DMA2 通道 3 接收至调用者的流块，观察到 IDLE、满块或显式停止后撤回硬件借用。
ES0340 §2.10.2 的时钟偏差可能造成漏报 IDLE。

- 发送参考 [f103ze-uart4-dma-tx.toml](f103ze-uart4-dma-tx.toml)
- 接收参考 [f103ze-uart4-rx-dma.toml](../stm32f1_uart_rx_dma/f103ze-uart4-rx-dma.toml)
- 双工参考 [f103ze-uart4-duplex.toml](../stm32f1_uart_rx_dma/f103ze-uart4-duplex.toml)

发送独占 DMA2 通道 4／5 共用 IRQ59，并且只清除通道 5 的事件。接收占用 IRQ58。
只接收时仍保留 PC10 的租约，UART4 关闭发送并保持该引脚的 GPIO 配置。
三种 DMA 装配均排斥 SDIO。模型和 ARM 链接覆盖软件行为，实板时序待验证。

## F103ZE UART5 软件接线参考

`f103ze-uart5.toml` 复用同一应用装配 UART5 和 USART2。UART5 使用 APB1、
IRQ53、PC12 TX 和 PD2 RX，固定 HSI8、57,600 Bd、8N1。UART5 只增加一个独立
RX GPIO 保存记录，字节 IRQ、请求和工厂接口仍共用。停止先撤回中断及控制器，
成功归还 PD2 后才释放 PC12。若归还失败，平台保留对应记录以供重试。

DS5792 Rev13 §2.3.19 区分 UART5 与其余串口的 DMA 能力。PC12 和 PD2 分别与
SDIO 时钟和命令同脚，选定 SDIO 任何总线宽度时均排斥此路线。此参考仅声明软件
或模型范围，外接 3.3 V 串口波形和速率仍待实板确认。
