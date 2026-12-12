# GD32F405、F407、F425、F427、F450 和 F470

链接脚本按精确订货号的零等待代码 Flash 容量放置固件。片内 FMC 仍报告全部物理容量；显式的 `data` 分区可以使用数据 Flash。代码区与数据区的容量见各型号数据手册的功能表。

本包收录六份数据手册订购表中的 79 个精确料号。每个料号选择自己的封装引脚、
Flash 几何、主 SRAM 和可选 SRAM 域。编译宏、IRQ 编号、向量槽和 GCC 启动文件
由六个设备目录条目选择。主 SRAM 用于默认链接，可选 SRAM 和 TCM 独立计量。
1 MiB F450 的静态扇区布局描述 DBS=0 的复位配置，装配和启动代码不写选项字节。
详见 [SoC 事实](facts/soc.json) 和 [设备目录](facts/devices.json)。

| 已审裸机功能 | 范围 | 资源与运行条件 |
| --- | --- | --- |
| 系统时基 | 79 个料号 | 复位 IRC16M，TIMER1 的 32 位计数器分频至 1 MHz；溢出中断须在下一整圈前处理。 |
| GPIO 输入、输出 | 79 个料号封装表中的普通 I/O | 按绑定引脚生成掩码。输入支持无上下拉、上拉和下拉，输出为 2 MHz 推挽。只取得选中的 GPIO bank 时钟，撤回时逐位归还。 |
| EXTI GPIO 边沿 | 79 个料号的已审普通 GPIO | EXTI0–4 各自使用单独向量，5–9、10–15 分别共享向量。同组可选择多条不同线路，所有发布者使用同一优先级。 |
| 内部 CRC | 79 个料号 | 32 位输入字，初值 0xffffffff，多项式 0x04c11db7。选择时编入 CRC SPL，运行时检查 AHB1 CRC 时钟。 |
| 芯片 UID | 79 个料号 | 96 位出厂标识从 0x1FFF7A10 读取。数字器件号或修订查询返回 `NX_ERROR_UNSUPPORTED`；勘误修订依据封装丝印。 |
| USART0 | GD32F470ZGT6 | PA9/PA10 AF7，8N1、中断发送、有界接收。排空完成以 TC 为准。 |
| SPI0 字节轮询 | GD32F470ZGT6 | PA5/PA6/PA7 AF5，PA4 作低有效 CS。APB2 从 IRC16M 取得 16 MHz，按每个 endpoint 的频率上限选取分频。 |
| 启动复位原因 | 79 个料号 | GCC 启动在清零 BSS 后调用 SystemInit。此处保存 RCU_RSTSCK，查询可同时返回七种黏滞标志，包括欠压和两种看门狗。标志保留到显式清除或掉电。 |
| CAN0 静默内部回环 | 79 个料号 | 16 MHz APB1；四个 IRQ；标准、扩展及远程经典 CAN 帧。28 个过滤器组归 CAN0，CAN1 保持空闲。 |

| 定时器 PWM | 79 个料号，TIMER2_CH0/PA6 AF2 | IRC16M/APB1 除以 16，固定 1 MHz 时钟，周期 2–65535 tick。停止时 PA6 主动推挽输出低。 |
| 独立看门狗 FWDGT | GD32F470xx 的 IRC16M 配置 | 独占 TIMER4 的通道 3，从内部捕获每八个 IRC32K 上升沿。距上次重载不足七个完整周期时返回 STATE。 |
| ENET RMII | GD32F470ZGT6 软件参考与 DP83848CVV | HXTAL 25 MHz 生成 240 MHz HCLK，MDC 使用 /102。MAC 和 PHY 共用独立的 50 MHz RMII 参考。静态描述符环和 DMA 缓冲限于 192 KiB 主 SRAM。 |
| 保留日历 | GD32F470ZGT6 | 32.768 kHz LXTAL，24 小时制。独立预置程序在 BKP0 确认日期有效后才接管日历。 |
| RTC 平滑校准 | GD32F470ZGT6 | 独占备份域，预置 LXTAL，显式 CMSK 脉冲屏蔽。A/B 修订限当前窗口。见[软件参考](../../../tests/integration/assemblies/gd32f470_rtc_smooth/README.md)。 |
| I2C0 主机消息 | GD32F470ZGT6 | PB6/PB7 AF4 分别作 SCL/SDA，开漏并需外部上拉。APB1 为 16 MHz，标准模式名义 100 kHz，七位对端地址。 |
| I2C0 target | GD32F470ZGT6 | IRC16、PB6/PB7 AF4、单一 7 位地址。每个装配选择有限 RX 或 TX，使用 EV/ER 中断。见[软件参考](../../../tests/integration/assemblies/gd32f470_i2c_target/README.md)。 |

板包可用 `pad-pc0` 等标准路由绑定一个已焊出的普通引脚；控制器必须与
封装坐标中的 bank 一致。同一 bank 的不同 pad 可分别选择输入与输出。调试、
BOOT1、晶振和备份电源开关管脚需专用电气合同。F425/F427/F470 的 PA9/PB13
还受 USB VBUS 禁用时电压上限的约束。板级预留照常参与冲突检查。既有
`gpio-pa4`、`gpio-pa4-input` 和 `gpio-pd7` 保留原授权范围。
[九个 bank 的 ARM 软件参考](../../../tests/integration/assemblies/gd32_bonded_gpio/)

GPIO 输出保持原有推挽默认值。经 Board 电气约束授权后，可在既有输出模式中
选择 `output_type = "open-drain"`。接管前断开原驱动，核对 latch 和输出类型再
启用。IR、静态对象和厂商寄存器路径见[PE2 软件参考](../../../tests/integration/assemblies/gd32_gpio_open_drain/README.md)。

EXTI 使用 `exti-pb6` 等精确封装路由。上升沿、下降沿与双沿收集都要求显式
队列容量和逻辑优先级。硬件将多次变化合并到一个 pending 位，报告时间取自 IRQ
处理时刻。双沿方向取自当时的管脚电平，队列溢出产生显式丢失记录。终止一个发布者
仅撤回其线路，最后一条线路才关闭向量并恢复原优先级。异步系统唤醒与去抖需单独配置。
[PB6 与 PC9 共享向量的消费程序](../../../tests/integration/assemblies/gd32_exti/)

[独立 SPI0 装配](../../../tests/integration/assemblies/gd32f4xx_startup/spi-only.toml)支持单端点、
全双工、四种时钟模式和两种位序。一次传输包含完整 CS 区间，输出计数仅包含已读回的字节。
超时或故障后，调用者从公开 bus 执行恢复，确认 SPI 停止和 CS 锁存器回到高电平后方可重试。
此参考只描述 MCU 路由，实际对端、SCK 时序与 CS 电平待台架观察。

GD32F470ZGT6 的 SPI0 还提供 [有限双向 DMA 软件参考](../../../tests/integration/assemblies/gd32f470_spi_dma/)。
设备在裸机 IRC16 上以标称 1 MHz 使用模式 0 和 8 位字，由两个 DMA1 通道处理
主 SRAM 中的缓冲区。服务核对通道撤回和 SPI 线端空闲后才发布完成。

GD32F470ZGT6 的 [有限发送装配](../../../tests/integration/assemblies/gd32f4xx_startup/dma-tx.toml)
在裸机 IRC16 上以 PA9/PA10 AF7、115200 baud、8N1 运行。
`dma-tx` 将 USART0_TX 连接至 DMA1 通道 7 的子外设 4。
16 位计数器单笔最多接受 65,535 字节，缓冲区须属于生成的 DMA 可读域。
USART0 的接收中断独立工作。DMA 完成后，调用者继续保留请求与缓冲区，
直到任务服务确认 DMA 关闭、请求源撤回、PA9/PA10 配置保持及 USART TC。
若确认 DMA 计数仍为
初值，则撤回后可以直接归还尚未送入 USART 的取消请求。失败与取消报告零确认
字节。通道拒绝关闭或寄存器回读失败时，保留所有权供重试。观察到时钟、复位
或路由身份中断时，保留借用，尝试关闭该实例的两个 IRQ，等待设备复位。
正常停止先确认 USART0 中断已撤回，再释放 DMA 与接收会话。

[I2C0 装配](../../../tests/integration/assemblies/gd32f4xx_startup/i2c-only.toml)通过公开端点发送一字节，再以连续 START 读取两字节，末尾发送 STOP。装配中的 0x52 是测试对端。事务支持多个读写消息，各消息重新寻址；进度计入已确认发送和已读出的字节。地址 NACK 后，确认 STOP 结束、主机已释放、AERR 清除且角色回读正常，端点即可按设备协议重试。同一控制器的另一端点仍须等待总线空闲。数据 NACK 保留已确认的字节数。仲裁丢失后不发送 STOP。数据 NACK、仲裁丢失、超时或清理失败须显式恢复，恢复要求两根线均为高且控制器空闲。外部上拉、应答器及时序待实物观测。

F4xx 用户手册修订 3.5 第 560–561 页与 F403 用户手册修订 3.3 第 439–440 页均给出相同的主接收 Solution B。二字节读取在 START 前置 POAP，在清 ADDSEND 前清 ACKEN。共用事务内核使用两系列的同偏移主机寄存器；F403 的 GPIO/AFIO 及 APB1 门控需要独立接入。F470 本装配保留滤波寄存器复位值。来源见 [F4xx 资料及勘误](facts/references.json) 和 [F403 资料](../gd32f403/facts/references.json)。

[生产消费工程](../../../tests/integration/assemblies/gd32f4xx_startup/)通过
`find_package(Nexus CONFIG REQUIRED)` 选择独立的 GPIO、GPIO 加串口或 CRC 加 UID
装配。生产构建使用锁定的 [Firmware Library 3.3.3](../../../vendors/gigadevice/gd32f4xx/)。
[外置参考包](../../../tests/integration/providers/declarative_gd32f470/)独立校验供应商锁，
与生产包共用 GPIO、USART 和时基的 C 实现。

各数据手册的封装表、参考手册章节和 53 项勘误处置见[资料审查](facts/references.json)。
实际板卡连线、示波器时序和 HIL 状态由[板卡目录](../../../boards/)单独记录。

F470 的看门狗启动后只能通过复位撤回。软件使能接受 157 至 32760031 微秒的
标称请求；产品需自行安排第一次及后续喂狗。DS Rev2.3 表 4-19 只给 IRC32K
典型值，运行状态的最短、最长时限均为零。自动硬件启动选项同样保留不可撤回
效果。当前模式适用于复位启动和运行态，深睡眠与待机未作软件或实板验证。

[CAN0 内部回环装配](../../../boards/gd32f470_liangshan/assemblies/can-loopback.toml)使用两个 32 位标识符掩码规则，分别路由至 FIFO0 和 FIFO1。SCMOD 与 LCMOD 同时生效，RX/TX 与外部网络断开。发送顺序按标识符优先，扩展 ID 0x1fffffff 只用邮箱 0；软件不自动重发。总线离线后须由调用方显式恢复，恢复序列尚未结束时返回 BUSY。此运行模式尚未做实板测试。

梁山派的 [CAN1 内部回环装配](../../../boards/gd32f470_liangshan/assemblies/can1-loopback.toml)
使用 GD32F470ZGT6、IRC16M 与 500 kbit/s 标称速率。CAN1 处理帧、FIFO 和 IRQ63–66，
过滤器经 CAN0 FCTL 分区。此装配选择 split 0，两个过滤器位于 bank 0、27。
平台独占 CAN0 时钟与过滤器域，先检查静置的 CAN0，再取得 CAN1。关闭时先排空
CAN1 的消息和中断，释放 CAN1 后复位并释放 CAN0 过滤器域。同一装配只选择一个
CAN transport；高级双控制器运行需要独立的共享生命周期实现。物理回环和实际时序的验收状态为 `not_executed`。
[GD32F4xx 用户手册 Rev3.5 §§26.3.2、26.4.17–22](https://www.gd32mcu.com/data/documents/userManual/GD32F4xx_User_Manual_Rev3.5.pdf)

F470 的 18 个精确料号提供内部 TRNG 的 `entropy:rng-words`。IRC16M 继续驱动
CPU 与 TIMER1；选择该控制器时独立取得 IRC48M、CK48M 选择器和 AHB2 TRNG
时钟。已有 USBFS、USBHS、SDIO 或 CTC 的时钟约束会阻止不兼容的切换。每次启动的
首字用于建立比较基准，相邻重复字、当前或锁存的种子/时钟错误都会停止数据发布。
`nx_entropy_fill` 接受有限截止时间；读取失败时清除整个调用者缓冲区。真实噪声质量、
温压范围及统计性质需要物理测量。[公开消费装配](../../../tests/integration/assemblies/gd32f4xx_entropy/)

[PA6 PWM 软件参考](../../../tests/integration/assemblies/gd32f4xx_pwm/)要求板级负载能接受低电平空闲和主动推挽。TIMER2 是 16 位向上计数器，自动重载为周期减一；比较值为零时持续低，为周期值时持续高。运行中暂存的占空比随更新转移，受两份勘误所述计数上升沿限制。启动时先在 GPIO 低电平隔离下配置计数器，确认定时器运行后才将 PA6 切换至 AF。首次连接时的脉宽未经测量。TIMER1 保留作平台时间计数，TIMER4 可供独立看门狗使用。外部 PWM 波形尚未测量。

### 片内可选 RAM

在装配的 `[memory.regions.tcm]` 或 `[memory.regions.addsram]` 中填写
`limit_bytes` 即可选择该料号实际具备的存储区。用 `nexus/core/memory.h` 的
`NX_MEMORY_TCM_DATA`、`NX_MEMORY_TCM_BSS`、`NX_MEMORY_TCM_NOINIT`
标记变量，附加 SRAM 使用对应的 `NX_MEMORY_ADDSRAM_*`。栈和堆仍在主 SRAM。

芯片复位入口先初始化主 SRAM。家族的 `SystemInit` 在构造器前确认 TCM
时钟已开启，再从 Flash 复制各所选区域的 DATA、清零 BSS。NOINIT 保留进入复位
时的内容，应用需自行建立有效性。TCM 仅供 CPU 数据总线访问；DMA 缓冲使用
可达的 SRAM。各封装与容量的附加 SRAM 以精确料号事实为准。
[GD32F4xx 用户手册 Rev3.5 §1.3.2、§4.3.10](https://www.gd32mcu.com/data/documents/userManual/GD32F4xx_User_Manual_Rev3.5.pdf)

### GD32F470ZGT6 梁山派高速时钟

`hxtal25-pll240` 从 PH0/PH1 的 25 MHz 晶体取时钟。主 PLL 输入分频 25、倍频
480，PLLP 除 2 后为 240 MHz，PLLQ 除 10 后为 48 MHz。AHB、APB1、APB2 分别
为 240、60、120 MHz。TIMERSEL 保持复位值，APB1 定时器为 120 MHz，TIMER1 的
PSC 为 119，计数间隔为 1 µs。APB2 定时器为 240 MHz。CK48M 仅为标称时钟，
USB 链路、PHY、时钟精度和电压条件各自需要验证。USART0 IRQ 收发可选此档。开启 NVIC 前校验 8N1 格式和实际波特率分频，新请求提交前校验所选时钟域。

冷启动在 IRC16M 上配置高档 LDOVS，验证 PLL 锁定与电压就绪后依次等待 HDEN 和
HDS 的确认，再切换 SYSCLK。退出时先验证 IRC16M 已成为系统时钟，再释放 PLL、
高驱动、电压设置和晶体。切换或撤回失败会保留收据，交由上层重试。前 768 KiB
代码 Flash 支持零附加等待，最后 256 KiB 数据 Flash 读取延迟不同。该计划限制
映像加载预算及前缀在代码 Flash 内，保持 FMC_WSEN 关闭并保留 FMC 的写保护。
[数据手册 Rev2.3 表 2-1、4-2、4-3、4-20 和 4-24](https://www.gd32mcu.com/data/documents/datasheet/GD32F470xx_Datasheet_Rev2.3.pdf)

### 梁山派浅睡

裸机 GD32F470ZGT6 的应用可显式链接 `Nexus::GD32F470Sleep`，使用
`nx_gd32f470_sleep`。调用者关闭自己的 ClockDomain，并确认所有借用已归还。
接口在屏蔽可配置 IRQ 后检查唤醒序号、当前系统时钟和 TIMER1 的睡眠门控，
随后至多执行一次 WFI。调用前后的微秒时间和既有 deadline 属于同一时域。
应用若要在指定期限内醒来，应预先配置能按时触发的唤醒中断。平台无法从 WFI
返回状态测出实际驻留时长。

[RMII 软件参考及接线](../../../tests/integration/assemblies/gd32f470_rmii/README.md)列出九个 AF11 管脚、PHY 绑带、收发格式及复位前置条件。测试覆盖 DMA 所有权、缓冲归还、硬件勘误、PHY 身份和协商。该接线尚未经过实板测量。

## USBFS 设备

GD32F470ZGT6 的 USBFS 软件参考使用 25 MHz 晶体、240 MHz HCLK 和 48 MHz PLLQ。PA11/PA12 接全速内部 PHY，PA9 隔离外部 VBUS，产品必须明确总线供电。设备模式以 PIO 提供两条 EP0 方向；SET_ADDRESS 在状态 IN 获确认后才写入地址。配置、约束和板测状态见[控制端点示例](../../../tests/integration/assemblies/gd32f470_usbfs/README.md)。

设备可只选 EP0、增加 EP1 双向 bulk，或再选 EP2 通知以运行 CDC。EP1 bulk
参考使用 64 字节 PIO，编译只读单 LUN 的 MSC 和 RAM 块设备。枚举、命令、
取消与复位恢复走公共 USB／Block 接口。见 [MSC 软件参考](../../../tests/integration/assemblies/gd32f470_usb_msc/README.md)。


同一软件板可选硬件计数模式 `raw-rmii-msc`。六个独立的 MSC 寄存器分别统计成功发送、一次或多次碰撞后成功发送、接收 CRC 错误、接收对齐错误和成功接收单播帧。计数值在本次会话内保留并饱和。读取会确认各自的阈值标志。

同一软件板的 `timestamp.toml` 选择八字描述符、单层 VLAN、散聚缓冲区和硬件收发时间戳。该装配使用独立 ENET PTP 时钟门，时域从每次成功初始化起算。外部 PHY 没有参与时钟同步。

RMII 软件板的 `wake.toml` 使用 MAC 的 Magic Packet 检测和 EXTI19 上升沿事件。收发描述符和借用全部归还后才能武装接收器。等待期间 MCU 维持运行时钟，外置 PHY 和独立 50 MHz 参考持续供电。成功返回要求硬件 MPKR 置位并完成跨时钟域清除。撤回失败时保留时钟和事件线供下次关闭重试。

梁山派专用 `key-stop.toml` 提供 `Nexus::GD32F470Stop`。它在 PA0 有外部
10 kΩ 下拉、保持复位 GPIO 输入、高有效 KEY_UP、裸机 IRC16M 且没有选中控制器
时使用。软件校验 nRST_DPSLP、看门狗选项、SysTick、中断和时钟的空闲状态。
原始微秒时域在成功关闭平台时结束。唤醒后既有 deadline 必须重建，前后两个时间戳
不能相减。如果中断或时钟撤回失败，调用同一 barrier 的 recover 接口，直到确认
恢复运行时域。该路径使用正常主 LDO 和 EXTI0 上升沿，保留原有选项字节。

### GD32F470ZGT6 IRC48M 校准

CTC 从已经起振的 32,768 Hz LXTAL 获取参考。32 分频后每个参考周期的标称计数为
46,875，重载字段为 46,874，CKLIM 按手册式 5-2 舍入为 28。程序清除陈旧标志后才开始等待新比较，
同时检查误差、遗漏参考、越界、时钟借用和截止时间。成功返回原始周期偏差、
计数方向和当前 trim；这些数值相对于外部晶体，实际频差需要标准仪器测量。
服务结束时先停计数器，再恢复原 trim、比较配置及所借 IRC48M 和 CTC 时钟。
实例要求独占的裸机 IRC16M 平台，并保留 PC14/PC15 和现有 RTC 备份域状态。
程序链接 `Nexus::GD32Ctc`。[公开消费程序](../../../tests/integration/assemblies/gd32f4xx_ctc/)

### 内部 Flash 读取

梁山派的 [只读装配](../../../boards/gd32f470_liangshan/assemblies/flash-read.toml) 通过强类型 factory 取得物理 Flash，偏移 0 对应主 Flash 起点。程序先校验芯片的实际容量，再把数据复制到主 SRAM。F405、F407、F450 按扇区提供几何。仅在 1 MiB 的 F450 上使用 DBS 切换扇区布局。F405、F407 忽略该保留位。F425、F427、F470 提供 4 KiB 页擦除能力，查询返回该最小物理粒度。

在 F450 和 F470 上，读取前覆盖检查整个请求范围的 D-bus 读保护，即使请求只在末尾跨入受保护扇区也会保留目标缓冲区。该装配只访问主阵列，读写权限由选定接口决定。Flash 忙时返回 BUSY，无需修改 FMC 门、选项字节或锁。数据手册和 ARM 软件验证不能给出实测擦写时间。

[Flash 检查装配](../../../boards/gd32f470_liangshan/assemblies/flash-inspect.toml) 通过同一个 FMC owner 查询选项、16 个 OTP 锁和 512 字节 OTP 数据。保护位图按物理保护扇区的地址顺序排列，3 MiB 器件的末五个扇区共用一个硬件保护位。BOR 档位对应数据手册中约 2.2、2.5、2.8 V 的典型下降阈值，具体上升阈值和容差按料号核对。写 OTP、永久锁定和修改选项返回 `NX_ERROR_UNSUPPORTED`。普通只读装配只链接主阵列操作。

## USART0 LIN

GD32F470ZGT6 的 PA9/PA10 可选择 LIN 模式。使用 8N1、1200–20000 baud，在 TOML 中指定 10 或 11 位接收 break 阈值。应用通过强类型 UART factory 取得接口，用 `nx_uart_lin_break_prepare` 提交 13 位发送 break；取消与超时均等待硬件发完后归还请求。接收端将独立的 break 标记为状态事件。参考配置使用芯片的逻辑电平，接入 LIN 总线需要外部收发器。见[装配示例](../../../tests/integration/assemblies/gd32f4xx_startup/lin.toml)。

### GD32F470ZGT6 数据区 Flash

裸机 IRC16、1 MiB 单 bank 软件参考能够以 32 位字写入数据区，并以 4 KiB 页擦除。
接口查询仍返回完整物理几何，写擦保护代码区和链接器映像。FMC 活动期间在主 SRAM
执行。产品提供电源、应用静默、看门狗和分区策略。见[可构建软件参考](../../../tests/integration/assemblies/gd32f470_flash/README.md)。

## GD32F407ZGT6 运行时钟

软件参考采用 8 MHz 晶体、168 MHz HCLK、42 MHz APB1、84 MHz APB2。链接器
限制映像在 512 KiB 快速 Flash 中。撤回时先确认 HCLK 降至 84 MHz，再按芯片勘误
等待后切至 IRC16M。见[配置与消费示例](../../../tests/integration/assemblies/gd32f407_clock/README.md)。

## PA4 DAC 定时更新

GD32F470ZGT6 的裸机 `irc16` 软件参考占用 TIMER5。应用通过 `nx_dac_write` 准备
通道 1 的 12 位数值，下一次标称 1 kHz 定时器更新把已准备值送至 PA4 DAC。
同一周期的多次写入保留最后一值。停止先撤回定时器触发，再确认数字空闲码。
[软件参考](../../../tests/integration/assemblies/gd32f470_dac_trigger/)记录电气与验证边界。
