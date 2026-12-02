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

[独立看门狗装配](assemblies/watchdog.toml)保留片内 IRC32K 和 TIMER4，用于核对重载间隔。
应用显式启动看门狗后，芯片复位才能停止计数。

规格书还列出 8 MiB SPI NOR、32 MiB 外部 SDRAM 和 TF 卡接口。本页分别列出已核对的 SDRAM 和 FPC2 显示装配。所收录资料的 PCB 修订与样板芯片修订尚待
实物核对，物理 HIL 为 `not_executed`。台架验收应记录顶标、调试器、供电和
固件摘要，分别观测 LED 预置电平、USART0 线速与接收字节。

[静态 FreeRTOS GPIO 装配](assemblies/freertos-led.toml)以复位 IRC16M 运行，
SysTick 计数 16,000 个内核时钟产生 1 ms 节拍。公开消费程序在静态任务中
每 250 ms 切换 PD7。TIMER1 的溢出中断以优先级 0 维护微秒时基，内核
使用 SVC、PendSV、SysTick 和逻辑系统调用优先级 5。LED 周期尚待实物观测。

[240 MHz 装配](assemblies/clock-240.toml)适用于换型后的 GD32F470ZGT6。板厂 FAQ
第 16 节的步骤 3.4 指定 240 MHz，板厂环境监测例程记录 25 MHz 晶体。
[高速串口装配](assemblies/console-240.toml) 也采用这个时钟，USART0 在 APB2 120 MHz 下使用分频值 1042，对应约 115163 baud。
默认串口装配使用 IRC16M。供电条件为 VDD 与 VDDA 相连且介于 2.6 和 3.6 V，数据手册典型值
为 3.3 V。软件证据覆盖冷启动、回退、TIMER1 微秒时基与 PD7 输出。实际电压、
晶体精度、启动时间和温度裕量须在样板上测量。
[板厂换型说明](https://wiki.lckfb.com/zh-hans/lspi/question/)
· [板厂晶体资料](https://wiki.lckfb.com/zh-hans/lspi/project/environmental.html)

[KEY_UP 深睡装配](assemblies/key-stop.toml)使用板载 PA0 按键的上升沿。板厂原理图
给出了 3.3 V 按键电源和 10 kΩ 下拉。裸机程序先归还全部借用，关闭旧 TIMER1
时域，再进入 Deep-sleep。唤醒后从 IRC16M 重新启动，调用者在新的时域建立
deadline，实际睡眠时长、唤醒电流及按键抖动仍需测量。
[板厂按键原理](https://wiki.lckfb.com/zh-hans/lspi/beginner/key-principle.html)

[CTC 装配](assemblies/ctc-lxtal.toml)从已经起振的 PC14/PC15 外部晶体获得
32,768 Hz 参考。首次上电后，板级程序须先使能晶体并等待稳定。CTC 只读取备份域
状态，保留已有的 RTC 日历与参考时钟。电路板教程给出了晶体配置，当前样板的频差、
温度特性及 IRC48M 绝对精度仍待实测。
[板厂 RTC 例程](https://wiki.lckfb.com/zh-hans/lspi/beginner/rtc.html)

[CAN0](assemblies/can-loopback.toml) 和 [CAN1](assemblies/can1-loopback.toml)
各有独立的经典 CAN 内部回环装配。CAN1 装配独占 CAN0 共享过滤器及时钟，
使用 CAN1 自有的邮箱、FIFO 和中断。两种装配均通过内部路径完成回环，
无需板级引脚或外部收发器。一个装配只选择一个 CAN 控制器。

## U2 SDRAM

板厂公布的 JLCPCB-001 core V0.1 图在 U2 标注 W9825G6KH-6I，U1 与 U2 之间的
39 条线覆盖 16 位数据、13 位地址、两个内部银行地址、两个字节屏蔽和六条时钟及
控制信号。板厂另行说明了 2022-12-05 起主控换为 GD32F470ZGT6。使用
[SDRAM 装配](assemblies/sdram.toml)时应核对 F470 顶标、U2 型号和板图版本。
[板厂原理图](https://www.szlcsc.com/info/14439.html) ·
[主控换型说明](https://wiki.lckfb.com/zh-hans/lspi/question/)

U2 工作在 device 0 的 0xC0000000 窗口，容量 32 MiB。HCLK 为 240 MHz，SDCLK
三分频为 80 MHz。启动时 CKE 和两个 DQM 保持高电平至少 200 µs，然后执行全银行预充电、
八次自动刷新和模式装载。CL 为 3，ARINTV 为 605，对应工业级器件在 −40 至 85 °C
范围内每 64 ms 刷新 8192 行。程序通过公共接口独占借用整个窗口，归还借用后进入
自刷新并撤销映射。引脚释放后的数据保持时间没有保证。堆、栈及静态段使用片内 SRAM。
[Winbond 数据手册 §7.1、§9.5](https://datasheet.lcsc.com/lcsc/1811101710_Winbond-Elec-W9825G6KH-6I_C97572.pdf)

ARM 示例保留原值，跨 24 个半字地址位写入和查回不同模式，再恢复内容。软件测试仍需用
实板补足上电斜率、DQM/CKE、SDCLK 占空比、读写建立/保持、温度下刷新和完整地址空间验证。

## FPC2 RGB 液晶屏

[RGB 装配](assemblies/rgb-panel.toml)使用换型后的 GD32F470ZGT6、U2 SDRAM 和已连接
FPC2 的 C7380512 扩展板。原理图从 FPC2 引出时钟、HSYNC、VSYNC、DE 和
RGB565 十六条颜色线。PB0、PG10、PG12 选择 AF9，其余信号选择 AF14。FPC1 的
8080 接口有独立接线。PD13 通过 LCD_BLK 控制背光，初始低电平，应用在显示前拉高，退出时拉低。FPC2 的复位线按扩展板配置，参考程序沿用板厂软件的上电条件。
[核心板原理图](https://www.szlcsc.com/info/14439.html) ·
[板厂扩展板资料](https://wiki.lckfb.com/zh-hans/lspi/project/rgb-screen.html) ·
[屏幕组件规格书](https://atta.szlcsc.com/upload/public/pdf/source/20230526/A0C973B913327DDD76F33FA12A6CC026.pdf)

软件沿用该板公开驱动的 800 × 480 时序，水平同步、后肩和前肩分别为 10、150、
15 像素，垂直分别为 10、140、40 行。H/V 同步和 DE 低有效。PLLSAI 提供标称
32 MHz 像素时钟，975 × 670 个周期约为 49.0 Hz。TLI 仅取 U2 内相互独立的
RGB565 帧。每次换帧会插入一次空白，以便通过 EXMC 自刷新核对旧帧取数已停止。
应用持有 CPU 借用时可以绘制两帧，必须归还整窗借用再提交显示。活动帧、待提交帧及
未能完成退出证明的帧都会阻止新的 CPU 借用。示例覆盖 U2 起始 1,536,000 字节。
当前软件模型验证了两帧显示的控制流程，面板实测时钟、极性、颜色、欠载和裕量待测。
[板级软件时序](https://github.com/RT-Thread/rt-thread/tree/master/bsp/gd32/arm/gd32470z-lckfb/board/ports)
