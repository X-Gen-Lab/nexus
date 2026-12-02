# GD32F470ZGT6 I2C0 target 软件参考

`assembly.toml` 选择有限接收，`transmit.toml` 选择有限发送。
每个装配仅选一个方向，通过 `nx_factory_i2c_target_ref` 取得静态端口。
两者均使用裸机和 IRC16，I2C0 以 PB6／PB7 AF4 开漏接入，
占用 I2C0 EV/ER 两条优先级 0 的中断。总线需要外部上拉，控制器侧速率
不超过 100 kHz，并支持目标端拉伸 SCL。配置中的 IRQ 延迟来自装配声明。
IRQ 延迟和总线电气参数的实物验收状态为 `not_executed`。

单一 7 位地址为 `0x52`。调用者通过 `prepare` 提供 1～256 字节缓冲区和
绝对 deadline。请求和接收缓冲区必须在链接的主 SRAM；发送数据可在主 SRAM 或链接的 Flash 镜像。
`submit` 成功后控制器端可发起事务。目标端线程调用
`service`，直到 acquire 观察到 `SETTLED` 后方可使用缓冲区。
接收以 STOP 结束，保留已收到的合法前缀。发送以最后一字节 NACK 结束，
提前 NACK 或在最后一字节后仍要求数据会报告协议错误。
未选方向、重复 START、双地址、10 位地址、SMBus、PEC 和 DMA 均超出参考范围。

固件入口编译并链接获取端口、借用、取消、排空、恢复和停止路径。
Native 测试以官方 SPL 和本地 C 实现执行线事件及故障。对端读写最终行为
需要连接实物设备后验证。该参考装配不声明特定 PCB 接线。
