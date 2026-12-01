# GD32F403

本包按 GD32F403 独立用户手册、数据手册和原厂固件库选择启动与寄存器。
[器件事实](facts/soc.json)保存 25 个订货号各自的 SRAM、物理 Flash 几何与
封装引脚。[资料索引](facts/references.json)记录了资料版本、文件身份及适用范围。
专属勘误审查状态为 `errata_not_assessed`，实板验证状态为 `not_executed`。

裸机使用复位态 IRC8M 和 16 位 TIMER1。TIMER1 的 1 MHz 计数器每
65.536 ms 回绕一次，中断必须在下一次回绕前获得服务。启动检查时钟选择、
总线分频、TIMER1 配置和 NVIC 占用。停止后旧的绝对截止时间失效。

GD32403Z-EVAL 的 GPIO 实例控制 LED2 所接的 PF0。GPIOF 的时钟由 GPIO
实例取得及撤回。片内 CRC 模式处理显式的 32 位字序列。空装配使用系统时基，也可读取芯片电子签名中的 96 位 UID。
板级选择和示例见 [GD32403Z-EVAL](../../../boards/gd32f403z_eval/README.md)。
