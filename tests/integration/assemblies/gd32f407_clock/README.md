# GD32F407ZGT6 运行时钟软件参考

裸机配置使用 8 MHz 晶体，PLL 的 PSC/N/P/Q 分别为 8/336/2/7。
HCLK 为 168 MHz，APB1 与 APB2 分别为 42 MHz 与 84 MHz。
TIMER1 使用 84 MHz 输入与 83 分频值建立 1 μs 时基。PLLQ 输出 48 MHz。
启动在系统切换前检查 HXTAL、PLL、LDO、高驱动和分频状态，等待次数有上限。

停机先把仍由 PLL 驱动的 HCLK 降至 84 MHz，确认读回后等待超过 20 个 HCLK
周期，然后切换 IRC16M。确认系统已切换后，才关闭 PLL 和高驱动并恢复初值。
降频和切换失败均保留资源取得凭据，便于再次撤回。应用应先关闭自己启用的
SysTick 和 DWT 计时用户。代码位于芯片的
512 KiB 快速 Flash 区。

引用 GD32F407xx Datasheet Rev3.1 §3.3、图 2-7、表 4-21，以及
Device limitations of GD32F45x/F40x Rev1.5 §2.1.1。晶振、时钟精度、供电
和实际切换时间的实板状态为 `not_executed`。
