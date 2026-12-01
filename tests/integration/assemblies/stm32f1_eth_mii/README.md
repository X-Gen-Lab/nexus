# STM32F107 MB784 C.1 以太网软件参考

装配固定为 STM32F107VCT6、外部 25 MHz HSE、72 MHz HCLK 和裸机。DP83848CVV
使用独立 25 MHz X1，JP2 开路、JP3 接 2–3、JP4 接 1–2。JP11–13 接 2–3，
JP14 接 1–2。MII 使用 PD8–PD12 的已核对重映射路径，PC1 和 PA2 供 PHY 管理。

RMII 选择 `f107vc-rmii.toml`。装配要求实板安装默认未装的 50 MHz U2
（SM7745HEV-50.0M），JP2 闭合、JP3 接 1–2、JP4 开路，JP11–13 接 2–3。
U2 为 DP83848CVV X1 和 MCU PA1 提供公共参考，MCU 仍以独立的 X3 25 MHz
建立 72 MHz HCLK。PD8 接 PHY pin 39 的同步 RX_DV，PD9／PD10 接 RXD0／1。
MCU 的 RMII_CRS_DV 在该接线下只按全双工接收数据有效信号使用。

同一 MB784 C.1 板的 `f107vc-rmii-mco.toml` 使用 PA8 MCO。JP2 闭合、JP3 接
1–2、JP4 接 2–3，U2 必须未安装。PA8 与 PHY X1、MCU PA1 共用参考线，
板级 `phy_wiring` 只选一种时钟来源。构建前还应核对板修订、实际跳线和外部
驱动条件。

采用 DS6014 表 63 的 25 MHz 晶体方案。PLL2 与 PLL3 共用 `/5` 输入分频，
PLL2 `×8`，主 PLL 仍输出 72 MHz，并保留 USB 的 48 MHz 计算。PLL3 `×10`
输出 50 MHz。MCO 选择 PLL3 时钟本身，PLL3 VCO 为 100 MHz。系统在确认
PLL3 锁定后才把 PA8 切到复用输出，回收时先确认 MAC 已释放，再断开 MCO
并恢复 PA8，最后停止 PLL3。启动毛刺、占空比、参考时钟精度及实际 PHY 复位和
互通仍需实板测量。

应用从强类型 factory 取得同一个控制器的 Ethernet 和 MDIO 端口。以太网使用
普通四字描述符、全双工 10/100 Mb/s 和 TX 存储转发。应用负责 PHY 地址、外部接线
和协商结果。链路模式变化必须等当前会话关闭后重新启动。

[`f107vc-vlan.toml`](f107vc-vlan.toml) 在同一 MII 接线上选择 `mii-vlan`。
应用取得 `eth_frames` 和 MDIO 接口。该装配以两个 TX 和两个 RX 四字描述符
接纳单片段帧。每个 RX 缓冲区占 1524 B，接收视图保留单个 0x8100 C-tag 和 TCI，
去掉末尾四字节 FCS。时间取自任务取得借用时的 Core 单调时钟，VLAN 成员资格由
应用处理。

该装配显式开启 `checksum_offload`，允许对未加 VLAN 标签的 IPv4 帧请求
`NX_ETH_FRAMES_CHECKSUM_IP_HEADER`。MAC 使用单个普通发送描述符插入 IPv4 首部
校验和。应用继续负责接收、传输层和带标签帧的协议校验和。省略选项时由应用负责
所有协议校验和。

[`f107vc-vlan-tx-sg.toml`](f107vc-vlan-tx-sg.toml) 选择同一 MII 路线的
`mii-vlan-tx-sg`。四个 TX 描述符支持每帧最多四个 DMA 片段，片段首址按四字节对齐。
驱动先交付后续描述符，再交付首描述符。缓冲区和片段数组持续借用，直到末描述符
确认整帧完成或复位确认撤回。RX 保持单片段，应用提供协议校验和。

[`f107vc-vlan-tx-sg-ptp.toml`](f107vc-vlan-tx-sg-ptp.toml)
使用顺序描述符环保存 MAC 硬件时间戳。末描述符写回时间戳后可按环推进，
归还 RX 描述符时恢复缓冲区地址。硬件时钟读取使用装配内独立时域，事件时间戳
来自 MAC 的帧边界观测。软件参考覆盖二进制亚秒转换和缺失捕获，物理精度及
设备间同步待测。

停止时等待 IRQ、TX 和 RX 借用。控制器以复位后的描述符表地址确认撤回，失败时
保留原有存储。外部 PHY 及 MII TX_CLK、RX_CLK 在整个撤回过程中保持运行，
链路 down 后仍需供钟至停止完成。驱动持有 DMA2 时钟直至 MAC 彻底关闭。
这落实了 ES022 的 TX FIFO 与睡眠限制。软件参考只构建，板上走线、实际帧与停止时序未执行。

[UM0600 Rev 5，第 17、35 页](https://www.tme.eu/Document/aece8c709b198489a4f26cf104594d1a/CD00212441.pdf) ·
[DS6014 表 28、63](https://www.st.com/resource/en/datasheet/stm32f107vc.pdf) ·
[RM0008](https://www.st.com/resource/en/reference_manual/rm0008-stm32f101xx-stm32f102xx-stm32f103xx-stm32f105xx-and-stm32f107xx-advanced-armbased-32-bit-mcus-stmicroelectronics.pdf) ·
[ES022](https://www.st.com/resource/en/errata_sheet/es022-stm32f105xx-and-stm32f107xx-device-errata-stmicroelectronics.pdf) ·
[DP83848C 数据手册，§4.4、§4.5 和 §5.9](https://www.ti.com/lit/ds/symlink/dp83848c.pdf)
