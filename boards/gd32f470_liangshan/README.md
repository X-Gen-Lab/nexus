# 立创·梁山派 GD32F470ZGT6

本包对应立创料号 C5162177。核对主控顶标后选择此包。立创在 2022 年 12 月
5 日后将主控从 GD32F450ZGT6 换为 GD32F470ZGT6，早期 PCB 资料中会出现
F450。[板卡规格书第 3 页](https://atta.szlcsc.com/upload/public/pdf/source/20230213/6B1DB78304135B42B965394F965429D1.pdf#page=3)
· [立创换版说明](https://wiki.lckfb.com/zh-hans/lspi/question/)

[裸机装配](assemblies/led-console.toml)使用片内 IRC16M。逻辑信号
`status` 控制 LED2，PD7 高亮，启动预置低电平。`console` 的 USART0
使用 PA9 TX、PA10 RX、AF7，装配选择 115200 8N1。连接调试转接板或
3.3 V 串口对端，核对地线、交叉收发和实际连接。PA13、PA14 留给 SWD。
[LED 原理图](https://wiki.lckfb.com/zh-hans/lspi/beginner/led-principle.html)
· [USART0 配置](https://wiki.lckfb.com/zh-hans/lspi/beginner/uart.html)

[独立 CRC 装配](assemblies/checksum.toml)使用片内固定多项式 32 位 word 接口，
无需占用引脚。

规格书还列出 8 MiB SPI NOR、32 MiB 外部 SDRAM 和 TF 卡接口。这些资源与
外接显示屏各自需要相应驱动与验收。所收录资料的 PCB 修订与样板芯片修订尚待
实物核对，物理 HIL 为 `not_executed`。台架验收应记录顶标、调试器、供电和
固件摘要，分别观测 LED 预置电平、USART0 线速与接收字节。
