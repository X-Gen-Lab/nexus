# 显式时钟准入与退出屏障

本机制以调用者提供的精确 consumer token 跟踪时钟使用，不分配内存，不创建任务、
固定最大池或全局电源注册表。它服务于平台生命周期，不自行实施功耗策略。

`Nexus::ClockDomain` 只向使用者发布公开头和 Core 类型。显式睡眠目标私有链接
`nexus_clock_domain_guard` 以检查 span 和执行浅睡。冷态装配单独使用
`nexus_clock_domain_lifecycle`。这两个目标仅提供受信声明，均不选择 SoC、OS 或
平台组合。

特权 owner 关闭新准入，分别驱动每个 consumer 停止，再检查绑定 epoch 的零借用
屏障。操作在保存并恢复输入状态的 Arch 短临界区内管理 metadata。

## 所有权与上下文

可信静态装配 owner 包含公开的 `nexus/platform/clock_domain_owner.h`，提供实际
`nx_clock_domain_t` 存储并调用 `nx_clock_domain_construct`；不需要添加私有 include
路径。这个头只公开存储和构造，字段不是应用控制接口；冷态生命周期和内部 span
检查分别由平台装配和电源适配私有使用。普通 consumer 包含
`nexus/platform/clock_domain.h`，通过 opaque
指针与 token 使用准入、释放和屏障，不接触 owner 存储。

token 必须保持存活和不变，直到该原对象成功释放；复制字段不能释放被保留的对象。
容量约束准入和输出别名扫描的工作量。owner 存储必须覆盖全部 token 和 barrier 的
生命周期，不能通过重新初始化来回收仍可观察的 epoch。

生命周期只有一个串行特权 Thread owner；consumer acquire／release 也可由同 CPU
可配置 IRQ 调用。NMI、fault handler、SMP 和宿主 signal 不属于此 guard 合同。

`close` 不取消 I/O，`quiescent` 不证明未登记 consumer 已停止。本机制不停止 Tick、
修改 PLL、重置 deadline 域或替 OS 作决策。调用与失败责任见
[时钟域和睡眠合同](../../docs/reference/contracts/platform/clock-domain.md)。
