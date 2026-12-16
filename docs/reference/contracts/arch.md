---
id: reference.contracts.arch
type: reference
audience: maintainer
source_language: zh_CN
---

(reference.contracts.arch)=
# CPU、原子操作与运行时装配契约

本契约适用于 M0、M0+、M3、M4、M7、M23、M33、M55、M85 的软件机制，以及
Native 模型。实现入口为 [Arch](../../../arch/README.md)，具体配置例子和整平台边界
见 [Cortex-M 支持说明](../platforms/cortex-m.md)。CPU 软件支持、具体芯片集成和
物理验收分别建立证据；增加 CPU profile 不增加 SoC、Board、外设或 HIL 资格。

ESP-IDF 端口的独立边界见 [Arch 实现](../../../arch/README.md)和[托管接入](../../guides/esp-idf.md)。RV32 与 Xtensa 的本核中断令牌只能在原核恢复。跨核元数据使用 IDF 临界区，原子字位于对齐的片内数据 RAM。C3 的无 A 扩展配置仅在单核下用本地 IRQ 保护读改写。屏障不证明 DMA 已排空。下文的 PRIMASK、CPU Runtime 和内核独立性约束限于自主管理端口。

## 唯一事实与依赖方向

`tools/configure/cpu.py` 校验显式 CPU/IRQ 事实，返回不可变 `CpuProfileIR`。
同一解析器服务完整 SoC 装配与外部 CPU runtime 装配，派生编译选项、原子操作
后端、IRQ mask 类型和维护的 FreeRTOS port。编译器宏用于验证所选指令集，
不能替代具体芯片的 DSP、可选 FPU、MVE、cache、MPU、DWT 或 SAU 事实。

完整平台由精确 SoC facts、Board 接线和一份外部 TOML 生成静态 typed factory。
CPU runtime 只读取一份 `runtime.toml` 和它指向的 `cpu.json`，不生成厂商驱动、
链接脚本、向量表、启动、pin route、设备对象或 factory。两种装配都禁止用
CMake cache、运行时寄存器探测或第二份默认配置覆盖已验证事实。

Arch 不依赖 SoC、I/O、内核或厂商 SDK。Core 的 acquire/release publication
直接使用编译器 load/store，不依赖 Arch；OS 与日志的 RMW 使用 Arch 原子端口，
可选 OS 使用 Arch 的合法上下文与掩码机制。产品提供任务、栈、TCB、缓冲区、内存
布局、保护策略和恢复责任。CPU runtime 的 `clock_hz` 是配置事实，不设置时钟，
也不生成可用于 request deadline 的单调时钟源。

在 Cortex-M 和 Native 中，`Nexus::Arch` 提供基础原语、浅睡眠和 `nx_arch_features().security_state`。缓存维护和冷态缓存控制需另链接 `Nexus::ArchCache`，MPU、SAU 和 CMSE 需另链接 `Nexus::ArchProtection`。仍须核实所选 CPU 的能力与调用上下文。

直接调用 `nx_arch_cycle_snapshot` 时链接 `Nexus::ArchCycle`。`Nexus::IOCycleProbe` 已声明该依赖。Native 的快照调用始终返回 `false`。

生成的 IRQ 周期探针自动链接 `Nexus::IOCycleProbeRaw`，提供观测的开始、结束和快照操作。任务代码调用 `nx_uart_word_port_service_observed` 或 `nx_spi_dma_transaction_service_observed` 时，显式链接 `Nexus::IOCycleProbe`。

## CPU 局部互斥与上下文

`nx_arch_irq_save/restore` 保存并恢复输入 PRIMASK，token 只在同 CPU/线程内
严格逆序使用一次。BASEPRI/FAULTMASK 在存在时保持原值。仅允许特权 Thread
或可配置 IRQ 使用该互斥域；NMI/HardFault 不被 PRIMASK 屏蔽，不得并发访问
其中的元数据。token 不是内核 critical-section token，也不是跨核/跨安全域锁。
被屏蔽段只更新有界元数据，不调用内核、回调，不等待、分配或复制 payload。

`nx_arch_irq_masks` 是查询快照，不是 restore token。Baseline M0/M0+/M23
不读取不存在的 BASEPRI/FAULTMASK。IPSR 身份、特权和安全状态分别查询：异常
号不等于 SoC IRQ ID，也不证明可以调用 FreeRTOS ISR API。Handler mode 的
特权不能由被中断线程的 CONTROL.nPRIV 推断。

DMB、DSB、ISB 保留各自的排序语义，不证明 DMA 排空、外设 idle、缓存一致性或
request SETTLED。DWT 只读显式允许且已启用的特权周期计数器，不启用、不复位；
不可用时返回失败且保留输出。频率变化、暂停和 32-bit 回绕使它不能替代单调
deadline 时钟。真实 IRQ latency、特权切换与周期上界仍需目标芯片测量。

具体核的外部 IRQ 上限：M0/M0+ 为 32；M3/M4/M7/M23 为 240；
M33/M55/M85 为 480。SoC 必须给出实际有效 vector 范围，不能以体系结构最大值
代替芯片事实。M0/M0+/M23 固定 2 个优先级位，Mainline 按事实声明 3～8 位。
系统异常不计入外部 IRQ；CMSIS 寄存器数组容量不是处理器能力上限。
M33 的 DSP 是可选实现，必须声明 `dsp`；关闭时生成 `+nodsp`，不能使用
编译器默认的 DSP 指令能力替代芯片事实。M4/M7/M55/M85 固定具备 DSP，
M0/M0+/M3/M23 没有该扩展；矛盾事实直接拒绝。

这些边界核对了 ARM 的 [M23 TRM](https://documentation-service.arm.com/static/63dbc7dc53e02459952dba53)、
[M33 NVIC](https://documentation-service.arm.com/documentation/100230/0100/Introduction/Component-blocks/Nested-Vectored-Interrupt-Controller)、
[M55 NVIC](https://documentation-service.arm.com/documentation/101051/0101/Nested-Vectored-Interrupt-Controller-/NVIC-features)
与 [M85 NVIC](https://documentation-service.arm.com/documentation/101924/0101/Nested-Vectored-Interrupt-Controller-/NVIC-features)。
M7/M55/M85 的 cache line 为 32 bytes，仍须显式声明芯片是否实现对应 cache。

## 32-bit publication 与 RMW

`nexus/arch/atomic.h` 只操作仍然存活、自然对齐的 `uint32_t`。初始化发生在
发布前；所有并发访问使用这些 helper 或兼容的编译器原子操作，不能混入普通
读写。它不用于 MMIO，不保证 DMA 或其他 bus master 的原子性。

Acquire load/release store 在所有维护的 CPU 上使用编译器原子指令，不屏蔽
IRQ。成功 compare/exchange 使用 acq_rel、失败使用 acquire；失败会更新调用者
私有 `expected`，不会伪造 spurious failure。fetch add/sub 返回原值并按 32-bit
模数运算。发布状态与被发布 payload 的生命周期仍由 owner 负责。

M0/M0+ 的 RMW 使用固定范围的 saved-PRIMASK 读改写，再恢复输入 mask。
仅同 CPU 的特权 Thread/可配置 IRQ 可并发参与；NMI、HardFault、非特权线程、
另一个核、DMA 或另一个安全域不能同时访问该存储。这是 CPU 局部机制，不宣称
lock-free 或 bus atomic，也不静默链接 libatomic。其 masked 范围没有循环、
回调、分配、阻塞和 payload copy；有界指令序列不等于已测得最坏 cycles。

其他核使用编译器 lock-free word RMW。独占指令可能重试，lock-free 不等于固定
周期上界。M23 属于这一后端，不能依据它没有 BASEPRI 就归为 M0 的 RMW 后端。
停用对象前必须停止所有访问者；release/acquire 不自动回收 request、通知或队列。

## Cache 与指令同步

`cache.h` 区分 data clean、invalidate、clean-invalidate 和 instruction sync。
能力来自精确 CPU facts，维护的 cache line 为 32 bytes；零表示没有该能力。
每次操作要求非零、完整 line 对齐的范围，地址/长度不得溢出 32-bit CPU 地址
空间，不向外取整。调用者独占每一整条 line，并排除其他 CPU、DMA 和安全域的
访问，保持 cache 配置稳定。

只允许特权 Thread/可配置 IRQ；操作不自动屏蔽 IRQ、不启用 cache。存在但关闭
的 cache 返回 UNSUPPORTED。instruction sync 在任何维护写入前检查全部相关
cache，调用者还须阻止该范围的执行。函数不 flush 无关 dirty line、不验证代码，
也不进行全局 branch-predictor 维护。

Invalidate 可以丢弃 dirty data，调用者明确承担这一后果。DMA receive 的前置和
排空后的维护由具体 provider/产品协调；cache 操作本身不证明 DMA idle，也不
结束 request/buffer 借用。工作量随 complete line 数量增加，不能笼统称为 O(1)。

`cache_control.h` 单独提供 reviewed M7 的冷 Cache 启停；其他 CPU profile
明确返回 UNSUPPORTED，不能从范围维护能力推断全局启停支持。调用者提供零初始化、
独占且不复制的控制对象，要求特权 Thread、PRIMASK=1、BASEPRI/FAULTMASK=0，
并排除 DMA、NMI/HardFault 和其他使用相关内存的执行者。可信复位或此前成功完成
自有 clean/disable 才能建立已知干净的冷状态；CCR 位为零不证明外来 dirty line
不存在，不允许认领未知 bootloader 状态。内存属性、执行与一致性政策属于调用者。

实现先核对 M7 身份和维护的实际 set/way 几何，再取得所选 I/D Cache 责任，
保存并恢复 CSSELR；失败读回不能报告成功。部分失败保留 owned mask 或 selector
恢复责任，必须保留同一对象并重试 disable，不能根据当前 CCR 重新认领外来状态。
disable 只在所有 provider/DMA 排空后执行；D-cache 全 set/way clean 到 CCR
关闭使用无 stack/call 的 leaf，并保留 DSB/ISB，避免最后 clean 后重新产生局部
dirty line。工作量随实际 set 数量增加，不承诺固定延迟。该机制不改变输入 mask，
不自动发现设备或分配存储，也不建立 DMA 一致性的完整系统合同。

## MPU 编码与单区域编程

`mpu.h` 保留独立 v7 size/subregion 格式与 v8 base/limit/MAIR 格式。纯 encoder
在任意 profile 上可用，拒绝非法或保留编码、错位和不完整边界，不截断/取整，
失败保留输出。输入和输出不能重叠。编码不证明 SoC 可达性、DMA coherency 或
产品权限正确性。M0+ 的可选 MPU 属于 ARMv6 PMSA，使用兼容 RBAR/RASR 格式；
这不改变其 ARMv6-M 指令架构。M0 不提供 MPU 编程能力。

实际 region programming 要求本安全域内特权 Thread、输入 PRIMASK=1、MPU
已经 disabled，并由调用者独占 selector 和对应状态。实现先校验 profile、字段、
实际 TYPE region 数量与上下文，再写所选区域；保留 CTRL 和输入 RNR，不自动
启用、不 clear 所有 region，不访问另一个世界的 alias。Handler 或 enabled MPU
调用被拒绝，不通过自动关 MPU 改变保护策略。

MPU 和 SAU 单区域编程的成功表示已验证参数并按架构要求完成寄存器写入及屏障；
它不声明全配置逐项 readback、实际访问权限测试或物理隔离。不能把 Cache 冷启停
的 selector/CCR readback 保证继承到这些接口。增加读回验证必须先审查具体寄存器的
RES0、读敏感字段和实际实现范围；失败还须保留调用者原有的恢复责任。

v8 MAIR 更新只改变指定 byte，保留相邻属性。调用者拥有使用该 attribute 的
所有 region 与有效内存策略；实现不做 cache 维护。MPU 的后续 enable、重配和
上下文切换属于 Arch 层之外的 OS 或产品集成责任。平台已有明确范围的
[FreeRTOS MPU 用户任务集成](os/execution.md)，其 CPU、
任务、存储和系统调用边界由 OS 合同维护；不能只依据 Arch encoder 或单 region
programming 推导这些能力，也不能扩大到未维护组合。

## 安全状态与 SAU

`security.h` 查询此 image 的显式 single/Secure/NonSecure 状态。查询不授权
跨世界访问，也不探测或推断真实 SoC IDAU policy。SAU encoder 验证精确的
32-byte base/inclusive-limit 与 NSC 标志，失败保留输出。

只有明确 Secure 编译与事实声明了 SAU 的 image 可以进行 SAU MMIO。写/清单个
region 要求 Secure 特权 Thread、输入 PRIMASK=1、SAU disabled 和独占 ownership；
实际 TYPE region 数量在写入前校验。保留 CTRL、ALLNS、输入 RNR 和其他区域，
不 enable SAU，不使用跨世界寄存器。NonSecure/single image 不写 SAU MMIO。

IDAU、重叠规则、Secure boot、NSC veneers、双世界 gateway、共享资源协议、密钥
和安全升级由产品/具体 SoC 接入承担。Secure-only 或 standalone NonSecure
FreeRTOS kernel 编译不代表已支持成对世界 context、Secure task gateway 或用户
MPU task 隔离。这些项目未建立物理验收证据。

## NonSecure 内存权限观察

`nonsecure.h` 只在 Secure 特权 Thread 中观察完整跨度的 NonSecure 非特权
read 或 read/write 权限，使用真实 CMSE 指令并同时检查安全归属和 NS MPU。
检查不解引用指针；拒绝空指针、零长度、地址溢出和非法 access，相邻合法区域
也可能被保守拒绝。Native、single-state 和 NonSecure image 返回 UNSUPPORTED。
该机制不要求存在可编程 SAU；固定 IDAU 也可以建立供检查的归属。

成功只是当时的权限观察，不 pin/copy/borrow，不鉴别 gateway 调用者，不证明
RAM、DMA 可达性、对象生命周期、总线防火墙或实际访问不会 fault，也不屏蔽
中断或冻结另一世界。集成者必须排除 MMIO、阻止归属和映射变化，并单独复制输入
快照、在不可逆效果前验证输出。具体安全世界和 gateway owner 必须由精确集成
提供；当前 F4 支持包不声明 TrustZone 接入或泛用异步跨域 transport。

## 验证与可支持性

GoogleTest/GoogleMock 在窄指令/MMIO 边界替换硬件，运行生产 C 算法，覆盖非法
字段/上下文在状态变更前拒绝、selector/mask 保存恢复和各可选能力组合。Native
运行真实递归线程互斥、C11 fence 与 publication/生命周期行为；Native cache/MPU/
SAU MMIO 返回 absent-hardware 结果，纯 encoder 仍可使用。模型不执行真实 NVIC。

锁定 ARM 编译器门禁分别验证九核的宏、ABI、对象、指令和未解析符号，再编译
所选 Core/Arch/OS kernel 组合。FPU/MVE/security 的可选组合按事实单独执行，不
从一种组合继承到所有组合。每次记录真实命令、返回码、工具身份与输出 hash。

维护门禁目前使用锁定的 `arm-none-eabi-gcc`。公共源码接受 GCC/Clang 的相关语法，
不等于已完成 Clang、Arm Compiler 或任意版本 GCC 的整套资格。生产 `atomic.h`
必须按函数验证 load/store/add/sub/CAS 的实际指令、内存序与 helper 依赖；IRQ save、
restore、查询和 barrier 也分别检查，不能用同一目标内另一个函数的指令填补缺失。
这些软件检查仍不测量 exclusive 重试次数、IRQ 延迟或最坏执行周期。

每次验证绑定实际源码、配置、工具与产物，范围见[验证边界](../platforms/qualification.md)。
生产 SoC 的精确器件与模式见[支持范围](../platforms/support.md)。
通用M7 Cache和其他CPU原语按自身软件范围验证，不建立相应SoC支持。
物理HIL为`not_executed`，编译不升级产品资格。
