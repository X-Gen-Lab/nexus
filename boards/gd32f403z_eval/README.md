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
USBFS VBUS/ID。装配默认保留未知跳线位置，板包只公开 LED2 和片内 CRC。
样板版本、上电、电气和时序待设备核对，物理 HIL 为 `not_executed`。
[用户手册图 4-5](https://www.gd32mcu.com/download/down/document_id/270/path_type/1)
