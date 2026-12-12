# GD32F403

链接脚本按精确订货号的零等待代码 Flash 容量放置固件。片内 FMC 仍报告全部物理容量；显式的 `data` 分区可以使用数据 Flash。代码区与数据区的容量见各型号数据手册的功能表。

本包按 GD32F403 独立用户手册、数据手册和原厂固件库选择启动与寄存器。
[器件事实](facts/soc.json)保存 25 个订货号各自的 SRAM、物理 Flash 几何与
封装引脚。[资料索引](facts/references.json)记录了资料版本、文件身份及适用范围。
专属勘误审查状态为 `errata_not_assessed`，实板验证状态为 `not_executed`。

默认裸机时钟为复位态 IRC8M，时基使用 16 位 TIMER1。TIMER1 的 1 MHz 计数器每
65.536 ms 回绕一次，中断必须在下一次回绕前获得服务。启动检查时钟选择、
总线分频、TIMER1 配置和 NVIC 占用。停止后旧的绝对截止时间失效。

GD32F403ZET6 的专用裸机装配用板上已运行的 32,768 Hz 晶振校准 IRC48M。
应用链接 `Nexus::GD32Ctc`，使用独立的 TIMER1 deadline 取得一次新的硬件比较，
然后停止校准并释放 IRC48M。该装配保留 PC14/PC15 的晶振连接，保持备份域与
CK48 时钟选择原值。普通装配和其他 F403 料号不引入该驱动。

GD32403Z-EVAL 的 GPIO 实例控制 LED2 所接的 PF0。平台在引脚实例启动前取得 GPIOF 时钟，全部实例关闭后恢复原有时钟状态。片内 CRC 模式处理显式的 32 位字序列。空装配使用系统时基，也可读取芯片电子签名中的 96 位 UID。
板级选择和示例见 [GD32403Z-EVAL](../../../boards/gd32f403z_eval/README.md)。

GD32403Z-EVAL 的 USART0 使用 PA9/PA10 默认 AFIO 路由、8N1、一次 TX 借用和带错误标记的 IRQ 接收。时钟使用 APB2 的 IRC8M，115200 baud 时 USART_BAUD 为 69。COM0 装配要求 JP5/JP6 均在 1–2，DB9 使用 RS-232。波特率范围 1200–115200，RC 实际误差、线路和收发时序等候实板测量。

## 评估板 168 MHz 档位

`hxtal25-pll168` 仅面向 GD32403Z-EVAL 上的 GD32F403ZET6 裸机装配。
目标 25 MHz 晶体经过 PREDV1 ÷5、PLL1 ×8、PREDV0 ÷10 后得到 4 MHz，
主 PLL ×42 得到 168 MHz。AHB、APB1、APB2 分别为 168、84、168 MHz。
TIMER1 取加倍后的 APB1 时钟，PSC 为 167，维持 1 µs 计数。

启动在 IRC8M 上准备 PLL 和高驱动，确认主 PLL、电压、高驱动和系统时钟读回
后启动 TIMER1。停止先撤回时基，按 SPL 推荐顺序为 AHB 逐级增大分频，再切换 IRC8M 并释放 PLL、晶体与电压。
确认失败时保留所有权供停止重试。此档仅审查 PF0 GPIO 和片内 CRC，映像须落在
前 256 KiB 的零等待代码 Flash。USB、FreeRTOS 和低功耗分别需要独立的时钟验证。
高速时钟与电气余量的物理验收状态为 `not_executed`。
[装配](../../../boards/gd32f403z_eval/assemblies/clock-168.toml) · [资料索引](facts/references.json)

## K2 深睡唤醒

精确 GD32F403ZET6 裸机装配在复位 IRC8M 下使用 K2 的 PA0 下降沿唤醒。
`nx_gd32f403_stop_enter` 先确认关闭的时钟消费者控制和外设空闲，再停止平台。
在 PRIMASK 屏蔽下，临时取得 GPIOA、AFIO、PMU 和 EXTI0，设置 Cortex-M4 深睡位。
撤回顺序先关闭 EXTI0，再清除本次触发的单线挂起位，归还门控并恢复 IRQ。
停机尝试开始即废止旧时间域。重新启动 TIMER1 后，`after_us` 属于新时间域，
两次采样的差值不能用来计算休眠时间。

准入读取 F403 的 Flash 选项状态，要求软件看门狗与深睡不复位，并验证无读取错误。
要求从复位启动，应用应在启动任何软件看门狗前使用此档。选择默认深睡电压和
正常驱动，冻结其他 IRQ，保留配置的原值。若按键已按下或固定
连线无法确认，跳过 WFI。撤回或重启失败时，持相同 epoch 调用
`nx_gd32f403_stop_recover`，确认恢复后再重新开放时钟消费者。
[装配](../../../boards/gd32f403z_eval/assemblies/key-stop.toml) · [资料索引](facts/references.json)

## CAN0 静默内部回环

GD32F403ZET6 使用 IRC8M 和 APB1 8 MHz，CAN0 的 IRQ 为 19–22。CAN0 取得全部
28 个共享过滤器并保持 CAN1 空闲。平台复用 GD32 的 CAN 生命周期和经典 CAN
公共接口，校验冷态、时钟和向量，停止时先撤回中断和借用，再复位并释放门控。
此装配只验证内部路径，实板时序状态为 `not_executed`。
[配置样例](../../../boards/gd32f403z_eval/assemblies/can-loopback.toml) · [资料索引](facts/references.json)

## 片内 Flash

FMC 只读模式提供全部 25 个料号的精确物理几何。数据区读写模式要求实际电子签名容量与所选型号一致，供电声明在 2.6–3.6 V，使用 IRC8M 裸机维护窗口。256 KiB 型号只支持读。写入以 4 字节为单位，擦除以整页为单位。首 256 KiB 代码区、已链接的完整镜像、跨 bank 操作、保护已启用的配置和选项字节均在写入范围之外。前 512 KiB 页长 2 KiB，其余页长 4 KiB。

单个已接纳的脉冲由 SRAM 中的指令闭包执行，临时屏蔽可配置中断并记录 TIMER1 回卷。维护窗口要求 SysTick、其他外设 IRQ 和 MPU 保持停用。读写返回后当前脉冲已结束；逾时或硬件错误可能留下一部分已写内容。可恢复的清理错误保留 FMC 所有权，调用 recover 只尝试复锁。BUSY 超过保护上限时，SRAM 代码记录终止状态并停驻，持续保留控制器。看门狗、掉电和实测擦写时序属板级验收。数据手册表 4-23 给出的字编程上限为 215 µs，页擦除上限为 500 ms。

| I2C0 能力 | 已审范围 |
| --- | --- |
| 主机轮询 | GD32F403ZET6、复位 IRC8M、APB1 8 MHz，七位地址、100 kHz |
| 引脚 | LQFP144 的 PB6/136 与 PB7/137，AFIO 默认路由，复用开漏 2 MHz |
| 消息 | 写、读与连续 START，共用 GD32 主机内核。地址 NACK 在 STOP 完成、主机释放、错误清除和空闲角色回读成功后可重试。数据 NACK 保留已确认前缀并要求显式恢复。仲裁丢失后不发送 STOP |
| 板级接线 | GD32403Z-EVAL 的 U4 AT24C02C，0x50，演示随机读取两字节。物理状态为 `not_executed` |

## I²S 连续发送

GD32F403ZET6 的 I2S1 支持 Philips 双声道 16 位块流。PB12 输出 WS，PB13 输出 CK，PB15 输出 SD。DMA0 通道 4 使用两个私有半缓冲。公共示例演示生产方补充整块、检测截止时间和停止后的借用交还。实际采样率和服务间隔见[软件参考装配](../../../tests/integration/assemblies/gd32f403_i2s/README.md)。板载 PCM1770 的主时钟、控制接口及模拟输出留待单独验收。


普通 GPIO 依据 25 个料号的封装引脚表，开放默认引脚浮空、上拉或下拉输入，以及推挽或开漏输出。PA13–PA15、PB3/PB4 保留调试，PB2 保留 BOOT1，PC13–PC15 涉及备份域。LQFP48 与 LQFP64 的 PD0、PD1 需要振荡器重映射，当前普通 GPIO 路线保留其复位用途。每个实例管理一个引脚，同端口实例可独立关闭，最后一名使用者释放时钟。已有 PF0 灯路线继续采用默认引脚，实板电平和负载仍待测量。

开漏输出使用已有 `output_type` 配置。PE2 软件接入见[参考装配](../../../tests/integration/assemblies/gd32_gpio_open_drain/README.md)。


[用户手册第 8 章与数据手册封装引脚表](facts/references.json)

## 独立看门狗

GD32F403ZET6 的 `watchdog:independent` 适用于声明 VDD、VDDA 为 3.3 V 的裸机
IRC8 软件参考。驱动复用 TIMER1 时基，确保两次喂狗之间满足 IRC40K 的最短间隔。
FWDGT 启动后不可逆，软件接收时钟或配置错误仍保留已启动状态。
[装配和时序合同](../../../tests/integration/assemblies/gd32f403_fwdgt/)
