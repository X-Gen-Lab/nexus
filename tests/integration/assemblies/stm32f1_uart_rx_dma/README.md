# F103 UART DMA 接收软件装配

`f103rb-rx-dma.toml` 选择 HSI8、PA3 和 DMA1 通道 6。应用通过强类型
factory 获取 RX 接口，提交调用者持有的 `nx_stream_t`，在任务中推进 `service`。
驱动确认通道与两个中断源退出后才交还有效块。调用者持有的块需要显式归还。

满块和应用停止独立于 IDLE。ES096 §2.9.2 说明偏离名义频率时可能漏报 IDLE。
块间重新挂载存在接收间隙。该装配使用单独的 RX 接口，I2C1 TX 不能同时占用通道 6。
有限和循环 RX 路线均保持 TE 清零。按 ES096 Rev15 §2.3.9，接收期间 PA2
仍须避开其他复用输出。System 持有 TIM2，保持 CH3 输出关闭。

## 循环 DMA 接收

[`f103rb-rx-circular.toml`](f103rb-rx-circular.toml) 以相同的 RX 路线选择
`rx-dma-circular`。DMA 持续写入 provider 私有的 64 B 环形缓冲。每次半满或
全满中断确认硬件仍在另一半写入，再把完整 32 B 复制到调用者的流块。每块容量
至少 32 B，已借出的块在归还之前保持有效。

115200 8N1 下每个半缓冲的名义填充时间约为 2.78 ms。中断延迟和复制时间必须
落在这个窗口内。确认相位异常、串口错误或无可用块时停止接收并记一次流间断。等待
`nx_uart_port_rx_stop` 成功并归还已有块后，调用者可检查 `stream.losses`，
重新初始化流并启动。显式停止只保留已发布的块，丢弃未发布数据。这一装配不使用 IDLE
分帧或外部流控，物理时序仍待验收。

[`f103ze-uart4-rx-circular.toml`](f103ze-uart4-rx-circular.toml) 选择 HSI8、
57,600 Bd、8N1、PC11 接收和 DMA2 通道 3。UART4 IRQ52 与 DMA2 通道 3
IRQ58 推进同一接收流，USART2 保留独立的 IRQ 字节端口。沿用 PC10／PC11
固定路线并保留与 SDIO 的 PC10 排他租约。UART4 的发送器保持关闭，PC10 保留原
GPIO 配置。57,600 Bd 下每个 32 B 半缓冲的名义填充时间约为 5.56 ms，最坏中断
延迟与复制耗时仍需实板测量。

## USART2 同时收发

[`f103rb-duplex.toml`](f103rb-duplex.toml) 的软件参考使用 PA2 TX、PA3 RX，
HSI8 和 115200 8N1。一个强类型 UART 实例编排 DMA1 通道 6 RX、通道 7 TX
和 USART2 中断。应用开启调用者持有的流，再提交独立的 TX 请求，定期调用
`nx_uart_port_service`。RX 池与 TX 请求及数据的存储范围须分离。

TX 等待真实 USART TC 才报告成功。RX 按已观察到的 IDLE 或满块结算。
停止 RX 后仍可排空 TX。最终停机还需消费者归还已借出的 RX 块。
两通道与后续 I2C1 DMA 模式排他。块间存在重新挂载的空窗，外部线路与
发送端 IDLE 时序尚无实板验收。
