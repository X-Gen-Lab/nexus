# Core：请求、时间与生命周期合同

Core 提供调用者持有存储的 C11 请求准入、完成状态、稳定控制身份、单调绝对
截止时间、可选观察和可撤销的资源事务。公共头在 `include/nexus/core/`，实现在 `src/`。
公共头不依赖设备、Arch、OS 或厂商 SDK。请求存储的特定编译条件见
[平台架构](../docs/explanation/platform-architecture.md)。Core 没有堆、全局注册表或隐藏执行线程。
I/O 具体实现、责任者和等待适配在这些基础合同上组合具体行为。

![FIG-06：Core 请求状态与借用](../docs/assets/diagrams/request-lifecycle.svg)

图表示当前辅助函数的迁移及调用前提，不承诺每个具体实现都有恢复 API。
图源与范围见[图册](../docs/reference/diagrams.md)。

| 入口 | 责任 |
| --- | --- |
| `src/request.c`、`include/nexus/core/request.h` | 请求、结果发布、稳定槽位／代次 |
| `src/time.c`、`include/nexus/core/time.h` | 截止时间与 32 位时钟扩展 |
| `src/request_observer.c` | 可选复制观察，不接管执行或回收 |
| `src/fault.c` | 默认无状态的弱故障观察 |
| `src/stack_observation.c` | 已静止栈的有界只读观察 |
| `src/silicon.c` | 获取 I/O 资源前的精确硅版本准入 |
| `src/lifecycle.c`、`include/nexus/core/lifecycle.h` | 静态资源取得与逆序释放，保留失败后的清理责任 |

## 静态冷态资源事务

`nx_lifecycle_plan_t` 显式连接只读表、上下文检查和每项的 `ops/state/config`。
`nx_lifecycle_state_t` 由调用者提供并首次清零。它只负责启动／停止，正常
I/O 调用直接使用设备接口。[托管平台](../platform/hosted/README.md)用这份计划
取得和撤回授权给 Nexus 的资源。自主管理平台的启动顺序另由 Platform 负责。

启动先检查完整表和执行上下文，再完成所有 `admit`，之后才依次 `acquire`。
`admit` 不写硬件、不保留引用。成功项必须按相反顺序 `release`；取得失败项
只有在 `retained=true` 时加入清理。具体时钟、引脚、句柄等责任记录保存在
该项的 C 状态中，通用引擎不推测硬件是否已回退。

释放在首个失败处停止，保留未清理前缀和原始记录。再次 `stop` 只重试剩余项，
已完成的后续项不重复释放。`primary` 保留启动失败，`cleanup` 独立记录清理
结果；清理成功不能覆盖原始故障。活动实例不能重新启动或换表，完整停止后
才可复用。上下文由显式、无副作用的 C 回调准入；引擎不改变 IRQ／调度状态，
调用者必须串行执行并确保各实例不重复拥有同一硬件。

事务初始为 `IDLE`，回调内用 `BUSY` 拒绝重入。取得成功后 `ACTIVE` 必须持有完整前缀，
清理失败后 `DRAINING` 仍须持有至少一项。若阶段与游标矛盾，停止返回 `NX_ERROR_STATE`，
不执行回调，也不重置责任记录。空计划可以处于 `ACTIVE`。

该机制不依赖 Arch、OS 或寄存器，也不动态分配、注册设备或解析依赖图。
pre-C 永久 SRAM、不可逆 watchdog 和 RTC／备份域责任不能直接放进可撤销
循环；这些资源由专门的启动和生命周期合同管理。

以当前锁定的 ARM GCC 14.3.1、Cortex-M4 hard-float、`-fshort-enums` ABI
实际编译测量：每项常量表 12 字节，每组操作表 12 字节，plan 16 字节，
独立引擎 RAM 状态 12 字节。状态包含 plan 身份、清理游标、两个结果和阶段；
驱动责任记录另计。显式使用 `-fno-short-enums` 后状态为 20 字节，不能跨 ABI 混用。
这些布局尺寸不代表最终链接 Flash 或实板执行时间。

`tests/behavior/io/static_lifecycle_test.cpp` 使用 GoogleTest／GoogleMock 检查准入、
顺序、部分失败、责任保留、逆序重试、重复调用和独立实例。

## 整平台冷态协调

自主管理平台通过生成的 `nexus_bindings.h` 提供生命周期入口。产品只调用
`nx_platform_start()`、`nx_platform_stop()`、`nx_platform_suspend()`、
`nx_platform_resume()` 和 `nx_platform_ready()`。需要诊断时，前四项可选用
`_diagnosed` 入口，结果和诊断值见[公开类型](../platform/include/nexus/platform/lifecycle.h)。
调用者串行化准入和撤回。停止前先排空访问者。同步重入返回 BUSY，保留外层诊断。

[平台协调器](../platform/private/platform_lifecycle_impl.h)在取得 System 前完成全部控制器准入，
回滚前再次检查执行上下文，即使检查失败也保留撤回责任。暂停会保留 System，空平台停止仍要
核对永久资源。通用可撤销事务的启动准入覆盖立即回滚，空闲停止不会触发任何回调。
这两项差异决定了各自的撤回顺序。二者共享每步是否保有责任的
`nx_lifecycle_acquisition_t` 合同，具体硬件收条只由驱动保存。

全平台只在完整启动或恢复后准入。停止或暂停失败后按原操作重试，禁止跳过尚未排空的控制器。
启动失败后若保留责任，应重试停止。恢复失败时保留 System，若清理失败则重试暂停。
恢复前由 SoC 所有者建立有效时钟域。具体故障与准入见
[平台合同测试](../tests/behavior/platform/platform_lifecycle_test.cpp)。

## 请求、唯一执行者与回收

REJECTED 不保留引用。接受后的链路借用请求和缓冲区，直到 acquire 观察
SETTLED；release 发布 SETTLED 是具体实现最后一次访问请求／有效数据。
取消、超时不撤销借用；排空失败时，QUARANTINED 存储保持有效。等待者观察
锁存状态，唯一执行者推进操作；队列适配器拥有外层请求，必要时使用独立内部
具体实现元数据。

首次只初始化未发布存储。`nx_request_prepare` 只重置 READY 或已消费结果的
SETTLED 实例代次；它无法发现适配器借用、控制命令或观察者，责任者
必须先等待退出它们。准入和推进由一个串行执行者完成；原子状态通过 release／acquire 形成可观察的判定条件，不是多生产者准入锁，也不依赖通知必达。

状态发布用对齐的 32 位原子读写。初始化仅用于尚未发布的存储，SETTLED
之前先写结果和完成量，观察者 acquire 读到 SETTLED 才可取结果。ARMv6-M
须针对实际编译器检查这些操作没有库辅助调用。64 位稳定槽位代次依赖适配器的
串行保护，不能假定在 32 位 MCU 上一次原子完成。DMA TC 只报告传输阶段，
仍须按设备合同等待线上完成并撤回 IRQ、DMA 和延后回调引用。

关闭顺序如下。

1. 关闭新准入，停止新增控制命令和观察绑定。
2. 保持唯一执行者取消并排空硬件／IRQ／DMA／延后引用。失败保留
   QUARANTINED 请求和有效数据；超时或观察者拆除引用均不允许回收。
3. 发布 SETTLED 前撤销全部具体实现引用，预先捕获独立存活的唤醒目标。
   待发通知不得继续保留请求，结清后不再访问请求／有效数据。
4. acquire 观察并消费结果；另行确认排队中的控制命令，等待退出任务、诊断、
   完成观察者以及已执行中的调用，在适配器保护区下拆除侧车。
5. 释放稳定槽位，之后才准备／重新绑定／回收存储。停止依赖前还须等待退出
   其他所有使用者。

适配器串行保护稳定槽位绑定／查找／释放。代次在该稳定槽位生命周期内
区分实例代次，不是全局通信 ID。`UINT64_MAX` 是最后可用代次；下一次绑定
拒绝且不改稳定槽位／输出。耗尽稳定槽位必须退休，旧命令仍可能访问时不能清零。
替换存储或重启责任者前，先等待退出全部控制者／观察者并撤回旧引用。

[UART／SPI 集成测试](../tests/behavior/io/io_owner_diagnostic_pipeline_test.cpp)
使用真实 Native 具体实现与责任者，验证排空失败、恢复结清、观察者拆除引用
后才允许具体实现停止。`core_lifecycle_test.cpp` 检查完整合法迁移矩阵、
准备拒绝、最后可用代次。C 合同的真实线程回归不靠唤醒提示观察发布；
这些测试不授权并发准入或无保护区的稳定槽位操作。

## 时钟域与有限等待

`nx_clock32_t` 要求唯一执行者、稳定非零频率和不中断计数器。最大观察间隔
严格小于 `2^32 / frequency_hz` 秒；1 MHz 时是 4294.967296 秒。一整圈后的相同
快照与完全未推进无法区分，辅助函数不能检测漏圈。预算包含空闲阶段、屏蔽状态区间、
Flash 维护、睡眠和责任者最坏延迟。成功时一起提交计数扩展与输出；非法参数、
别名或耗尽不改二者，输出须与完整扩展状态分离。

物理时钟在取得前及完整撤回后读零，活动时基的首个刻度同样可能为零。GD32F403
和 GD32F4xx 仍持有时基却无法确认计数条件时，读数返回 \`UINT64_MAX\`。此时
有限截止时间均已到期，构造新有限截止时间会失败。不能将该值作为新时间戳，
也不因此撤销已接受的借用。两族 TIMER1 更新确认失败或达到保留上界时，责任者
保留时钟，屏蔽中断，隔离更新源并调用故障观察。观察者返回后停驻。

物理时钟另有受审溢出／推进服务合同，通用扩展不能证明具体实现就绪状态。
停止、重启、换源、改频产生新域；撤销旧域前等待退出全部截止时间使用者。
数值相等也不使旧截止时间继续有效；这是生命周期规则，不在每个请求强制
保存代次。终端时钟故障保留借用，并执行所选具体实现保留责任停机。

真正有限的等待在准入前调用 `nx_deadline_finite_after(now, duration, &end)` 并
处理失败：拒绝非有限 now 或到哨兵值的求和，失败不改 end，零 duration 合法。
`nx_deadline_after` 仍有饱和为无限等待的明确语义。二者不读时钟、不证明就绪，
零时间值也不构成启动确认。

## 可选观察与故障捕获

请求观察者提供复制诊断视图，不是另一执行者。间隙／迁移计数
仅是采样观察，不是 IRQ 延迟、WCET 或全部中间迁移。稳定槽位比观察者
活得更久；调用者串行保护采样与请求复用／稳定槽位释放。辅助函数
拒绝输出与已知控制对象重叠，完整请求／有效数据／外部上下文跨度和
存活期仍由调用者保证。

弱 `nx_fault_observe` 默认无状态。产品可写一个有界 C11 覆盖函数，保存到
自有调试器可见记录。下面仅是最小片段，不包含时钟、任务名称或
动态指针：

```c
#include "nexus/core/fault.h"

static volatile struct {
    nx_fault_domain_t domain;
    nx_result_t reason;
    unsigned line;
} terminal_snapshot;

void nx_fault_observe(nx_fault_domain_t domain, nx_result_t reason,
                      const char* file, unsigned line) {
    (void)file;
    terminal_snapshot.domain = domain;
    terminal_snapshot.reason = reason;
    terminal_snapshot.line = line;
}
```

记录仅供终端停机后尽力取证，不保证并发读者看到一致快照，也不保证嵌套故障安全。`volatile` 不是锁或
release／acquire 协议。产品选择可写内存及保留条件。
钩子不能修复坏栈、建立安全输出、释放借用或依赖时钟、内核、传输层；
不改输入屏蔽状态，返回后终端路径仍保持停机。真实 FreeRTOS 保留责任停机测试检查
钩子、保留请求和 PRIMASK／BASEPRI／FAULTMASK。默认 Core 不加入
快照、队列、工作线程或记录。

## 栈观察与内存放置

`nx_stack_observe` 要求外部静止租约：责任者已停／等待退出，读取期间不能
在该栈运行或进入异常。提供原始涂色低地址区，排除活动栈帧、
当前 SP 和独立预算的异常／上下文预留区。启动建立 MSP 涂色
来源，辅助函数不推测。不得涂写仍在执行的栈，也不得为无界扫描长时间屏蔽 IRQ。
成本受字节数约束；预留区或等于涂色的写入可能隐藏使用，结果不是已证明
栈峰值。`tests/behavior/io/stack_observation_test.cpp` 覆盖边界、只读、
别名，OS 栈快照另行负责任务上下文规则。

放置宏每个声明仅作用一个静态变量定义，且装配已选区域：

| 后缀 | 复位初始化 | 调用者责任 |
| --- | --- | --- |
| DATA | 从 Flash 拷贝初值 | 同时预算加载／运行 |
| BSS | 清零 | 不提供非零初值 |
| NOINIT | 不拷贝、不清零 | 每次读前初始化或验证 |

选择 ADDSRAM／TCM／CCM／SRAM1／SRAM4 对应宏，无隐式后备实现。启动／链接器
测试和 ELF 检查拷贝／清零跨度、对齐、GC、预算。NOINIT 不保证复位／
掉电保留。除非精确 SoC 合同授权所选总线主设备，TCM／CCM 按仅 CPU 处理；
放置不授予 DMA 可达性、Cache 一致性、对齐或借用权限。
默认主栈和普通存储布局保持原选择。

## 静态缓冲区借用

选用 `Nexus::MemoryRegion` 时，调用者为每个独立可写对象准备一个固定的
`nx_memory_region_t`，指定起址、长度和只读地址检查函数，初始代次及借用标志清零。
`nx_memory_borrow` 按整块对象检查起址对齐、地址跨度、能力组合以及控制对象和输出
是否重叠。成功后由租约持有者独占这块存储。调用者负责避免多个控制对象指向同一块
存储，在跨核保护下串行操作，并在归还前撤回所有访问者和完成缓存同步。
`nx_memory_return` 只接受当前控制对象及代次的租约，排空失败保留借用以便恢复后重试。
计数耗尽时停用该控制对象。能力检查不证明指针来源、总线主设备约束或实际传输完成。

## 精确硅版本与验证

可选冷态 `nx_silicon_preflight` 在调用者建立合法权限／MMIO／安全
后、取得 I/O 资源前读取来源一次，不启时钟、不修硬件。策略、严格排序的
精确修订号规则与审核来源 SHA256 一起维护；摘要标识审核输入，
不是认证或勘误规避措施已应用证明。构建提供经过审核的已应用规避措施位掩码；
明确观察到的修订号数值零合法。

`allow_unreviewed` 不绕过禁止的修订号、缺少观察、设备组／密度
不符或缺少勘误规避措施。完成拒绝会复制原因但不授权启动；来源读取失败保留输出。
设备组／密度不证明封装／PCB／物理资格。
`silicon_admission_test.cpp` 使用真实预检和显式模拟身份来源检查这些区别。

`tests/integration/c_api/core_contract_test.c` 执行发布、准入、时间回绕和终态不变量。宿主结果不证明 MCU 中断排序或 WCET；
完整范围见[资格说明](../docs/reference/platforms/qualification.md)。
