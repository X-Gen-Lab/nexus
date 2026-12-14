# 有界 Modbus RTU 与显式 RS485 端口

`Nexus::ModbusRTU` 提供 task 中串行推进的 RTU 协议机制，不创建 UART、IRQ 队列、
worker、全局寄存器表或分配器。产品提供 register callbacks、RS485 transport 和
同一单调时间域的到达时间。入口见
[modbus_rtu.h](include/nexus/components/modbus_rtu.h)及 `src/modbus_rtu.c`。

实例静态保存至多 256 字节 ADU 与至多 125 个 register value。明确地址为 1～247，
0 仅作 broadcast；baud、每字符位数、TX／abort 有限预算由产品给出，不猜测电气。

## 协议和产品边界

外部 task feed 时间戳字节，再 poll 处理 silence 和有限同步响应。IRQ capture／queue
在外部，overflow 必须通过 rx_error 显式通知，不能把漏字节拼成有效帧。所有 feed／
poll／recover 串行，时钟与输入事件保持同域、单调。字节或溢出事件的时间戳失效时，
丢弃残帧。从下一次可信采样重新计算 t3.5 静默期，以免把帧尾误当作独立写请求。

register read 返回 coherent snapshot；write_atomic 要么提交所有 value，要么不改。
authorize_write 必须存在，对 broadcast 同样检查。关键写入的产品授权与互锁须在
并发产品状态下再次原子核对；RTU 和 CRC 本身不认证 peer 或 request。

## 有限发送与退出

首次使用前将 `nx_modbus_rtu_t` 零初始化。首次初始化失败时，修复端口后可重试初始化。
直至停止完成，端口使用同一单调微秒时钟。读数 0 有效，时钟不可用时返回
`UINT64_MAX`。write 与 drain 共享一个有限绝对期限。若计算结果达到无限等待哨兵
或溢出，拒绝开启 DE。每次端口调用都须在达到期限时判定超时。正常 drain 成功
要观察最后一个停止位。

即使 write 失败，端口也可能仍借用 TX。write 或 drain 失败后，用独立的有限预算
调用 `abort_and_settle`。成功结清须确认发送器静默，且 IRQ、DMA 和回调都不再引用
缓冲区。若无法表示清理期限或撤回失败，保持 DE 有效和 TX 内容不变。只有结清后
才能切回接收方向，方向切换失败也须保留实例和端口。

已初始化的实例锁存故障后，禁止重新提交、清零或重新初始化。读取 `primary` 和
`cleanup` 分别判断原始发送结果和最近清理结果。调用 `nx_modbus_rtu_recover`
恢复接收，或先会合所有调用者再用 `nx_modbus_rtu_stop` 退出。重试只执行未完成的
步骤。例如，端口已确认撤回成功但返回时超时，保留 DE 与 TX，重试从切回接收方向
开始。成功停止后再次停止返回 false，不调用端口。波形、收发器电压、串口时序、
现场网络与产品控制安全仍需具体板卡验证。
