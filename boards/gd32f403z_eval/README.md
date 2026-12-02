# GigaDevice GD32403Z-EVAL

本包依据 V1.1 原理图和 V2.0 用户手册，目标为主芯片 GD32F403ZET6。
GD-Link 是板上的独立调试器。目标晶振为 25 MHz，GD-Link 的 8 MHz 晶振属于
调试芯片。[官方评估板资料包](https://www.gd32mcu.com/download/down/document_id/270/path_type/1)

[裸机装配](assemblies/user-led.toml)选择目标片内 IRC8M，保留 PA13/PA14
用于 SWD。PF0 经 R13 驱动 LED2，高电平点亮，启动先预置低电平。
`status` 只占用 PF0。手册表 2-1 和图 4-3 给出管脚与极性。
[原理图和用户手册](https://www.gd32mcu.com/download/down/document_id/270/path_type/1)

[独立 CRC 装配](assemblies/checksum.toml)选择片内 CRC 的 32 位 word 接口，
保持 GPIO、串口和跳线空闲。

JP5 和 JP6 都接 1–2 时，PA9/PA10 通过 MAX3232 接 COM0 的 RS-232
线路，DB9 侧需要 RS-232 对端。两者都接 2–3 时，PA9/PA10 改接
USBFS VBUS/ID。[COM0 装配](assemblies/com0.toml) 显式选择两只跳线的 1–2 位置，使用 115200 baud、8N1 及双向中断。未知或 USBFS 的跳线配置会被拒绝。
PA9 和 PA10 经过 MAX3232 接入 DB9，外接对端应使用 RS-232 电平。
样板版本、上电、电气和时序待设备核对，物理 HIL 为 `not_executed`。
[用户手册图 4-5](https://www.gd32mcu.com/download/down/document_id/270/path_type/1)

[Flash 只读装配](assemblies/flash-read.toml)读取 GD32F403ZET6 的 512 KiB 物理几何。[数据区 Flash 装配](assemblies/flash-data.toml)显式使用 3.3 V 假设、4 字节编程和 2 KiB 页擦，前 256 KiB 和完整运行镜像受到保护。示例消费者仅读取一个字节。擦写、电压、掉电及实际时长尚未在此板执行。

[静态 FreeRTOS GPIO 装配](assemblies/freertos-led.toml)以复位 IRC8M 运行，
SysTick 计数 8,000 个内核时钟产生 1 ms 节拍。公开消费程序在静态任务中
每 250 ms 切换 PF0 上的 LED2。TIMER1 以优先级 0 扩展 16 位微秒计数，
每 65.536 ms 溢出一次。内核使用 SVC、PendSV、SysTick 和逻辑系统调用
优先级 5。LED 周期尚待实物观测。

[E²PROM 只读装配](assemblies/eeprom-read.toml)使用评估板原理图 V1.1 第 6 页
的 U4 AT24C02C。I2C0 默认 PB6/SCL、PB7/SDA 各经 4.7 kΩ 上拉至 3.3 V，
A0、A1、A2 和 WP 均接地，七位地址为 0x50。程序发送一个字地址，连续
START 后读出两个字节并 STOP，保持 EEPROM 数据原样。IRC8M 下总线名义
速率为 100 kHz。实际应答、上拉和波形待观测。参见用户手册 V2.0 图 4-9
（印刷第 12 页）。[官方板卡资料](https://www.gd32mcu.com/download/down/document_id/270/path_type/1)
