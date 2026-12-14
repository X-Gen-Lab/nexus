# 可选 SMBus packet PEC 适配器

组件在已有 I2C 端点上为写、读或先写后读的包计算和校验 packet error code（PEC）。
调用方提供存储和唯一的串行执行者。只调用同步事务时链接 `Nexus::SMBusTransaction`。
显式链接 `Nexus::SMBus` 可取得完整接口，包括同步事务和异步适配器。
实际可调用的操作取决于端点。未选组件时，普通 I2C 不增加字段、缓冲区或任务。

组件仅处理包级 CRC8。硬件主机模式、超时和 ALERT 采样由具体控制器实现。
ARA、ARP、Host Notify、动态 block count、命令、寄存器和重试策略归产品。
CRC8 用于发现传输错误，不能认证对端，也不证明完整的 SMBus 电气或协议符合性。

## 绑定与构建边界

公共合同在 [smbus.h](include/nexus/components/smbus.h)，实现为 C11。
`nx_smbus_binding_t` 是同一 endpoint、其 controller 和准确七位 wire address 的
只读组合。生成绑定从同一端点取得这三个字段。手工集成须保证地址准确，
`nx_i2c_endpoint_on_port` 只核对端点和控制器的归属关系。

在有 I2C 端点的装配中选择 `components = ["smbus"]`，包含生成的
`nexus_smbus_factory.h`，将原有的 `NX_I2C_DEVICE_REF_*` 传给
`nx_factory_smbus_binding_ref`。只读绑定复用原静态接口，不启动总线或取得引脚。
生成器只为七位地址 `0x08`～`0x77` 且支持双向传输的下列端点提供绑定。

| 已选 I2C 模式 | 使用方式 |
| --- | --- |
| `smbus-host-poll` | GD32F403ZET6 和 GD32F470ZGT6 的[同步主机示例](../../../tests/integration/assemblies/gd32_smbus/host.c)直接调用 `nx_smbus_transaction` |
| `irq-messages`、`dma-messages` | 端点提供 submit，控制器提供 cancel 和 service，由[异步执行者](../../../cmake/package/verification/smbus/services.c)推进 |

普通轮询、单向模式、十位地址及无效 ID 查询返回 NULL。未选组件或没有 I2C 端点时，
不生成辅助头和静态绑定。选中组件后，装配通过 `Nexus::SMBusSelected` 选择实现。
已选 `smbus-host-poll` 且无需异步 I2C 时使用 `Nexus::SMBusTransaction`。
其余情况使用完整的 `Nexus::SMBus`，包括混合装配。

## 载荷、缓冲区与 PEC

每个非空方向有 1～32 字节载荷，至少一个方向非空。上限包含调用方提供的命令和
计数字节。PEC 使用多项式 `0x07`、零初值，不反射，不做最终异或。校验覆盖各方向
的地址字节和整个包的载荷。

| 包形式 | TX 存储 | RX 存储 | I2C 请求 |
| --- | --- | --- | --- |
| write | const payload 后紧接一个明确授权的可写 PEC 字节 | 空 | 一个 write message，长度为 payload+1 |
| read | 空 | capacity 至少为 payload+1 | 一个 read message，末字节为 PEC |
| write/read | const payload，不追加 TX PEC | capacity 至少为 payload+1 | 一个 write 和一个 read，中间为 repeated START，PEC 仅在最终 RX |

仅写包的 `tx.pec` 必须指向同一连续分配内紧接载荷的可写字节。适配器不去除
const，也不复制或改写 TX 载荷。先写后读的 `tx.pec` 必须为 NULL。RX 全部容量、
TX 缓冲区、完整性输出或请求、适配器、绑定和传输元数据必须互不重叠。
外部集成还要保证这些存储与端口私有控制对象的完整范围分离。

## 同步事务

在中断未屏蔽的任务中，用与端口同域的 Core 有限绝对期限调用
`nx_smbus_transaction`。独占绑定并保持存储有效，直到调用返回。无需初始化
`nx_smbus_t`、提交请求或调用 service。每次调用前可将独立的 `integrity` 置为
`NX_SMBUS_PEC_NOT_CHECKED`。准入检查拒绝时，输出和发送尾字节保持不变。

通过检查后，组件将完整性置为 `NX_SMBUS_PEC_NOT_CHECKED`，仅写包先填入 TX PEC
再调用端口。传输失败或实际字节数不符时，不能使用 RX。收到完整包但 PEC 不符时，
返回 `NX_ERROR_IO`，完整性为 `NX_SMBUS_PEC_ERROR`。读或先写后读只有在返回
`NX_SUCCESS` 且完整性为 `NX_SMBUS_PEC_VALID` 时才能使用 RX。仅写包不验证对端的
PEC 策略。调用返回即归还缓冲区，失败时控制器仍可能需要恢复，不能自动重放。

## 异步请求与停止

首次使用前将 `nx_smbus_t` 清零，用 `nx_smbus_initialize` 绑定已配置的异步端点。
由同一未屏蔽任务初始化请求 base，再 prepare、submit 并调用 service。
prepare 不访问载荷或修改 PEC。submit
接受外层请求后，才写入指定的 TX PEC 尾字节并提交内层 I2C。此后内层即使拒绝，
submit 仍返回 SUCCESS 表示已接纳，外层以该错误结清。

内层 I2C 结清后，组件核对完整字节数及适用的 RX PEC，再发布外层结果。
调用方以 acquire 语义观察外层 SETTLED 后才可读取结果。成功计数为 TX 和 RX
载荷字节之和，不含地址和 PEC。读操作还须检查 `NX_SMBUS_PEC_VALID`，仅写包保持
`NX_SMBUS_PEC_NOT_CHECKED`。错误计数为零，仍可能已有远端效果或部分 RX 写入。

取消、超时或请求停止都不撤销借用。内层进入 QUARANTINED 时，保留请求、绑定、消息
和全部数据，等待原控制器显式恢复并继续排空。`nx_smbus_stop` 关闭本组件的新准入
并推进已有请求。成功停止后再次调用不会访问总线。所有消费者停止后，由控制器的
独立所有者归还硬件。重新初始化会递增代际，旧 READY 请求不能跨代提交。
销毁或复用所有者存储前必须会合所有使用者。

## 验证范围

[GoogleTest／GoogleMock 合同](../../../tests/behavior/components/buses/smbus_test.cpp) 执行生产 C，模拟
外部 I2C 和时钟，覆盖固定 PEC 向量、repeated START、错误、部分完成、取消、隔离、
陈旧 generation 和回调重入。新目标的维护构建、ARM、SDK 和实板结果分别记录；源码
或主机模型本身不建立硬件 SMBus 模式或物理资格，physical HIL 为 `not_executed`。
