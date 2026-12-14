# I/O：类型化接口与共享执行机制

I/O 为应用和组件提供公共 C11 类型，为 SoC 的具体实现规定操作、借用与退出
合同。公共类型不含厂商 Handle 或寄存器布局。实际模式和受审路线以
[能力矩阵](../docs/reference/platforms/capabilities.md)为准；公共头存在不代表每颗芯片实现
全部操作，也不授权未知 PCB 接线。

![FIG-04：factory 与静态实例](../docs/assets/diagrams/factory-instances.svg)

该图是精确参考装配，区分已有接口对象、共享方法表与独立上下文；查找不启动
硬件。当前通用装配与执行另见
[FIG-16](../docs/explanation/io-model.md)，范围与图例见
[图册](../docs/reference/diagrams.md)。

## 目录和构建边界

| 目录 | 责任 |
| --- | --- |
| `include/nexus/io/` | 公共类型、操作与所有权合同 |
| `src/api/` | 检查并分派到选定只读接口对象 |
| `src/mechanisms/` | 流、DMA 排空、唤醒、事务和观察 |
| `private/` | 无硬件依赖的验证、序列身份和日历 |
| `../soc/stm32/stm32f4/drivers/ip/` | F4 私有选编的受审 IP 算法 |
| `../tests/support/native/drivers/` | 显式测试 scope 的独立宿主模型 |
| `../tests/support/native/include/` | 仅由 NativeModel 导出的主机模型控制头 |
| `../soc/stm32/stm32f4/drivers/` | 按精确器件与模式选编的控制器实现 |

物理 Platform 按 CMake 源码合同编译选定控制器域与组件依赖；空装配仍有时间戳
和诊断辅助。显式 Native 测试模型与仅复用 CPU 的 Runtime
保留公共合同以接纳调用者自定义实现，不新增生产 SoC。所有配置组合可见公共头，未选操作
不成为第二个隐式具体实现；编译选择与最终 ELF GC 分别测量。

组件目标自己声明 I/O 域依赖。`Nexus::BMP280SPI` 和 `Nexus::TMP117I2C` 分别链接
`Nexus::IOSPI` 和 `Nexus::IOI2C` 同步端口，外部资源责任者也可提供端点。
按[操作选择目标](../docs/reference/contracts/build-system.md)，分别引入异步提交与推进、
帧、分段事务、DMA 事务或软件总线恢复。控制器仍由唯一的具体实现管理。
`Nexus::IOUART` 提供普通 UART、共享格式校验及必要 wake；word、连续流和 RS485
分别由 `Nexus::IOUARTWord`、`Nexus::IOUARTStream`、`Nexus::IOUARTRS485` 显式提供。
生产装配按实际模式连接扩展；App 自行装配 RS485 时显式链接适配目标。Native／Runtime
仍允许调用者提供实现，不因缺少 TOML 物理实例而丢失公共接口。
所选 SoC DMA 模式显式连接 DMA。ADC 的流 profile 与
依赖由 `Nexus::IOADCStream` 提供，所选 ADC 流模式连接该目标；ADC-group 的 block
模式按需连接共享 stream／DMA 目标。同步块设备和 USB 描述校验可独立使用。
异步块传输和 USB 控制器仍按实际路径保留 DMA 校验。
在 `nexus_io_domain` 中声明公共域即加入 Native 与 Runtime 的 `Nexus::IO`。
仅由依赖或独立目标引入的辅助域和扩展使用 `EXPLICIT`。物理装配始终按解析结果选域。
域静态库在选择或链接前排除构建，共享机制只编译一次；可选目标
仍可能出现在 `compile_commands.json`，实际选中的 Ninja 命令闭包和一次新构建
才能证明编译了什么。

## 静态实例与多态调用

每个选定实例具有只读接口对象，保存共享只读方法表和独立私有上下文。32 位
目标接口对象本身为 8 B，只读方法表、可变状态、选定缓冲区、已链接代码
另算。生成实例用精确静态存储，显式构造器用责任者提供的存储。

公共 API 验证接口对象后执行 `ops(context, ...)`，具体实现寄存器热路径可以私有
直接调用。缺失可选方法返回 `NX_ERROR_UNSUPPORTED`。不同具体实现／
模式表共存，不替换公共符号；IRQ 固定绑定实例，不逐字节查 factory。

factory 只为所选类别生成 ID、getter 与强类型包装，`NX_FACTORY_HAS_<CLASS>`
存在时表示当前装配有该类别；不表示全部模式或某个业务角色存在。已选类别的无效 ID
及可选扩展继续按各自合同返回 NULL。查询函数返回已有身份。查找、Platform 启动、
请求准入、推进服务、恢复、停止分开。SPI／I2C 控制器与端点身份独立，新产品
用强类型引用头文件；见[factory 合同](../docs/explanation/factory.md)。

RS485 集成优先用同一强类型 UART 引用取得 `nx_factory_uart_tx_binding_ref()`，
返回的 `nx_uart_tx_binding_t` 配对 transport 与精确上下文 validator；不支持的模式
或非法 ID 得到两个 NULL 字段。底层独立 getter 仍沿原查询合同提供。查询不分配、
不操作硬件、不准入传输；callback 不是实例认证。调用者独占 TX，并提供稳定
adapter／配置、GPIO 方向绑定、极性及建立／保持时间；不新增隐藏 owner 或任务。
RS485 的方向字段接收只读 `nx_gpio_signal_t*`，极性与单 bit 只由信号绑定保存；
完整接入与停止合同见 [RS485 电气适配](../docs/reference/contracts/io/uart-dma-rs485.md#rtscts-与-rs485)。

## 逻辑 GPIO 与公共 traits

普通组件可以接收只读 `nx_gpio_signal_t`，用 `nx_gpio_signal_write()`／
`nx_gpio_signal_read()` 表达逻辑有效状态。Board 集成一次绑定端口、单 bit mask
与极性；组件不解释物理引脚。绑定不增加可变 owner、锁或分配，端口继续验证授权。
同端口批量操作仍使用既有 port API；跨端口不承诺原子性。

TOML 的 `[gpio.<id>]` 可显式设置 `active_high`，仅接受单 bit mask。
`nx_factory_gpio_signal_ref()` 使用原 GPIO 强类型引用查询生成的只读信号；未声明
信号或非法 ID 返回 NULL。生成器证明信号属于该授权视图，手工绑定由集成侧保证。
读接口无法把未授权 bit 与实际 LOW 区分，不能用读取结果替代绑定校验。GPIO 初值
与逻辑极性独立；软件 I2C／SPI／OneWire 继续使用所需的物理电平和开漏释放合同。

以下是完整开发检出中[维护回归](../tests/behavior/core/polymorphic_mock_test.cpp)的绑定
片段，省略 mock 与断言，仅说明集成侧连接。Source SDK 不携带该测试；按包 manifest
的源码提交到原仓库阅读。`port` 已初始化且授权测试 mask `8U`；该值不声明任何
Board 接线。绑定与端口须覆盖所有使用者生命周期，调用者按返回值处理失败。

```c
const nx_gpio_signal_t enable = {&port, 8U, false};
nx_result_t result = nx_gpio_signal_write(&enable, true);
```

所选实例的公共只读描述位于 `nexus/io/traits.h`：领域 traits、通用
`nx_io_capability_t`／`NX_IO_CAP_*` 与增强 SPI traits 不再由 factory 定义类型。
I2C 使用 `nx_i2c_limits_t` 描述所选 provider profile，不另建无实现的长事务接口。
factory 仅在明确选择 metadata 时生成所选常量与 lookup；未选择不增加该实例数据。
组件可注入同类型 const 描述，无需包含生成器私有头。不可变能力不表示运行 ready、
不替代提交准入，也不证明物理资格；未知限额不是无限。详见
[SDK 使用与重新编译](../docs/guides/use-source-sdk.md)。

## SPI 轮询准入

普通 byte polling 允许精确原地 TX／RX，拒绝部分重叠；分段 transaction 保持 TX
不可变、RX 与各阶段元数据分离。完成结果必须与 payload、provider 控制状态和其
已知 MMIO 存储分离。实现先完成跨度与实例准入，再清零计数并执行；准入拒绝保留
原计数，不允许通过输出指针提前覆盖控制器或将不可变 TX 清零。传输开始后的错误
仍返回已完成前缀，CS／时钟撤回失败保留原静态恢复责任。

STM32F4 的直接 polling transfer 和 recover 要求未屏蔽的特权 Thread；非特权
调用返回 `NX_ERROR_CONTEXT`，不操作外设或清除原故障。该要求属于选定硬件
provider，公共接口仍允许软件或外部 provider 声明自己的合法上下文。公共合同以
[`spi.h`](include/nexus/io/spi.h) 和
[`spi_transaction.h`](include/nexus/io/spi_transaction.h) 为准。

## 控制器、并行端点和内存窗口

外部总线路径分开共享 `nx_external_bus_port_t`、显示存储体
`nx_parallel16_endpoint_t`、内存窗口 `nx_memory_window_port_t`。Platform
在 C 中准备控制器并获取显示存储体；factory 只返回稳定接口对象。并行字
调用同步完成，每次返回前结束所有 CPU 存储跨度的访问；显示组件消费公共端点／只读配置，
SoC 不导入组件协议或公开厂商类型。

内存窗口借用返回地址、字节数和代次，后续 CPU 直接读写该地址，
无逐访问分派。释放原稳定借用前须等待退出所有派生指针使用者。
`cpu-window` 与 `startup-memory` 是独立显式模式；后者整个镜像生命周期
持有 SRAM，不发放与已放置的全局对象重叠的整存储体借用。C 责任记录在
Platform 启动前已持有承载内存，上下文／预检／身份／启动失败都不能
抹除。全局停止在撤共享引脚／系统时钟前报告保留责任。几何
只描述选定事实，不证明实物焊接配置／时序；两类接口对象都不授予 DMA、
堆、外部栈或可执行内存权限。

F479 SDRAM 另有显式 `graphics-owned` 模式，所选 LTDC／DMA2D 通过
`memory_window` 引用取得各自的只读／读写区域；同一私有 bank lease 保留到所有
图形控制器真正完成硬件与 IRQ 冷退出。该模式不发放公共 CPU 借用，SETTLED
本身不归还 bank；配合式准入不提供 MPU 隔离。精确时钟、容量与带宽边界见
[FSMC／FMC 合同](../docs/reference/contracts/io/f4-external-memory.md#显式图形存储模式)。

## 借用、进度与排空

直接路径在允许上下文中由一个串行执行者推进。UART、SPI 和 I²C 的
`nx_*_port_service()` 直接报告分派结果。成功仅表示调用了一次对应实现，
进度和结清需按请求合同观察。请求和有效数据
始终调用者持有，但借用持续到 acquire 观察 SETTLED。取消／截止时间／失败
排空不撤销借用；具体实现先撤硬件／IRQ／延后引用，最后以 release
发布。QUARANTINED 保留存储和清理责任。
[所有权表](../docs/explanation/ownership.md)区分直接、固定 IRQ、跨任务
适配器、等待与停机。

DMA 内存完成、线上完成、请求结清是独立事实。
具体实现检查精确可达性、选定域、Cache 所有权和真实
撤销。有限与连续传输各有明确的借用、重新武装接收和背压合同。默认没有
强制 OS 锁、隐藏驱动任务、通用缓冲区池；精确范围见
[DMA／stream 合同](../docs/explanation/io-model.md)。

流的 reserve／publish／acquire／release／abort／stop 操作只访问与块数无关的
固定数量的元数据。停止时检查未归还计数，不在屏蔽 IRQ 的区间扫描或撤销已借用块。冷态
重叠验证检查完整选定块组，是不同成本；复杂度不证明 IRQ 延迟。

`nx_dma_storage_validate` 分开验证整个预留区和有效数据。例如对齐 64 B
预留区可承载 17 B 有效数据并独占两条 32 B 缓存行，具体实现仍可施加
更严格模式约束。地址／容量须满足对齐、完整 DMA 可见域、
可选整行几何；不取整、不分配、不隐藏中转缓冲区。
调用者给出受审几何／独占所有权，具体实现另验证模式／能力并
执行必要 Cache 维护。取消／截止时间不允许在排空并以 acquire 观察 SETTLED 前复用。

## 观察、USB 激活与证据

`nexus/io/diagnostic.h` 组合复制的请求／流观察与明确已知的生命周期、
责任者准入、推进服务时间、观察者等待退出事实，独立保留发现项位／
未知分组。请求不变不证明未调用 service；服务间隔判定必须有同一单调域中的时间戳与预算。辅助函数和原因键不读取实时硬件状态，不改变
所有权、不推进或恢复设备。SETTLED 不证明传输成功或观察者已等待退出。
流的未归还计数包括生产者、待消费和消费者持有的借用，普通游标的
忙不描述私有预提交游标；未知保留，零发现项不证明健康。

可选 [USB activation](../docs/reference/contracts/io/usb-lifecycle.md)保留独立不可变接口对象和
既有上下文。非零端点设置方法是有界控制器动作；外部
Chapter 9 策略拥有配置、回滚、普通数据包准入。不增加
默认工作线程或配置事务，公共声明保留上下文、部分效果
和完整停止责任。

Native、生产寄存器模型、选定 ARM 链接、物理 HIL 证明不同
性质。独立实例或目录组织不建立电气、实测时序或任意负载下无损；MCU 物理 HIL 保持 `not_executed`。
