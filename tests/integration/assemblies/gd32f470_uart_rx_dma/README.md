# GD32F470ZGT6 USART0 接收 DMA

本软件配置占用 PA10 的 AF7 接收输入、USART0 和 DMA1 通道 2 的请求选择 4。
系统以 IRC16 提供 16 MHz 的 APB2 时钟。应用通过 typed factory 取得
`rx-dma-idle` 端口，将流控制和槽位描述符放在链接声明的主 SRAM，提供一组
可由 DMA 写入的 RAM 块，再启动接收。本配置使用 8N1，接入验证选用 115200 baud。

USART0 的空闲或 DMA 满计数事件关闭当前块。ISR 记录边界并停止请求。
线程服务确认通道关闭、IRQ 退役及 DMA 地址撤回，再读取 UART DATA
清接收状态，发布实际接收字节数。过载、帧错误或 DMA 错误丢弃该块。
关闭接收时若观察到 USART 仍在接收下一帧，会保留已确认的前缀。观察到的丢失由
下一有效块报告。
未完成的块在显式停止时撤回。已经发布或借出的块由应用释放。
无法确认硬件已撤回时保留缓冲区并返回 BUSY。

服务显式推进下一块。块间接收存在空隙，发送方须使用适当的帧间隔或
产品层流控。无控制器后台任务，硬件接收只使用 PA10，生成装配不启用
发送和字节环形缓冲。当前软件证据为 Native 模型、ARM 目标和 SDK 消费；
PCB 接线、采样电气时序与吞吐留待实板。

原厂资料 [F470 数据手册 Rev2.3](https://www.gd32mcu.com/en/download/0?kw=GD32F470)
的 Table 2-4、2-7，以及 [F4xx 用户手册 Rev3.5](https://www.gd32mcu.com/data/documents/userManual/GD32F4xx_User_Manual_Rev3.5.pdf)
的 Table 10-3、§10.4.8 和 §19.4.1。
