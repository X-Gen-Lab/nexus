# STM32F103ZE 单线 SDIO 功能卡

`ze-1bit.toml` 选择 HSI8 和裸机，复用 PC8 DAT0、PC12 CLK、PD2 CMD、PC13 低有效
在位信号的独立软件参考载板。载板提供稳定 3.3 V、CMD／DAT0 上拉以及已消抖的在位信号。
软件仅接纳支持一位默认速度的纯 SD I/O 卡，`CMD5` 报告含存储功能时在复位前拒绝。

通过 `nx_factory_sdio_io_ref` 获取现有 typed view。启动执行 `CMD5`、`CMD52`
功能复位、重新协商、RCA 和选卡。可读 CCCR／FBR 和 CIS 指针，按 IOEx 回读和 IORx
确认启停单个功能，随后从已启用功能读取或写入一个寄存器字节。功能零的配置写入由
host 持有。`pending` 从 CCCR 读取当前挂起位。

本装配的能力查询只声明轮询控制。`limits`、CMD53 请求、块大小写入、IRQ 订阅和
数据传输接口均返回 `NX_ERROR_UNSUPPORTED`。停止撤回主机，清 IENx／IOEx，等待
功能实际停用，再取消选卡。任何撤回失败保留原 owner，允许同一会话重试。实板未执行。

依据为 RM0008 Rev21 §22.4.3–§22.4.5、ES0340 Rev17 §2.3.6–§2.3.8 与 SD I/O 规范。

## 有限 CMD53 只读

`ze-1bit-read.toml` 在同一载板和控制合同上增加单块 CMD53 只读。卡片须声明
CCCR 的 SMB 能力。先启用功能，再通过 `block_size` 明确写入并回读 FBR 的 4～512
字节二次幂块大小。请求中的单位和块大小须相同，使用 4 字节对齐的 SRAM。

提交仅启动命令，应用定期调用 `service`，每轮最多取 8 个 FIFO 字。1 位约 364 kHz
下一个字约 88 μs，连续读取时每 8 个字约 704 μs。应用需将最长服务间隔留在该时间
以内，并计入自身的执行与中断阻塞预算。传输完成同时要求
R5 通过、块 CRC、数据计数归零和主机撤回。失败后的缓冲可能含未确认数据，返回的
已确认字节为零。取消或失败会撤回主机并等待 CMD52 功能中止和 IORx 证据，撤回
失败继续保留借用。字节模式、写入、多个块、DMA 和 IRQ 保持未开放。

[SDIO Simplified Specification 3.00](https://www.sdcard.org/downloads/pls/)
