# GD32 PE2 开漏 GPIO 软件参考

`f470.toml` 和 `f403.toml` 分别选择 GD32F470ZGT6 和 GD32F403ZGT6
的 PE2 路线。Board 要求 `output_type = "open-drain"`，初始 latch 为高，
所以接管后 PE2 释放。装配与 Board 电气事实冲突时，配置器拒绝生成。

使用强类型 GPIO factory 后，通过 `nx_gpio_port_write` 写入 reset mask
拉低线路，写入 set mask 释放线路。读操作采样实际引脚电平。
接管时先断开原有输出，再装载 latch 和开漏配置。停止恢复接管前的字段和 latch。
外部上拉需要匹配电压、总线负载和速度；本参考使用独立软件板包，
物理 PCB 和线路电气验证状态为 `not_executed`。
