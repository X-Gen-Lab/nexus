# Hosted 平台的资源接入

厂商 SDK 拥有启动、调度器和系统服务。Nexus 使用
`nexus/platform/hosted.h` 的 `nx_hosted_t` 管理本次装配明确取得的资源。
每个独立计划保留一个清零、对齐、适合原子操作的静态控制对象。
控制对象不能在活动期间复制或重置。ESP-IDF 使用内部共享 DRAM。

1. 运行中的应用任务调用 `nx_hosted_attach`。不可变 `nx_lifecycle_plan_t`
   指定上下文检查、逐项准入和固定依赖顺序。调用者须保证计划只覆盖可逆资源，
   并让不同计划使用互不重叠的状态和硬件。
2. 同一对象的并发、重入接入、撤回和快照调用返回 `NX_ERROR_BUSY`。
   原子操作只保护独占权交接。资源回调在普通任务上下文执行。
3. 接入失败按 Core 生命周期合同逆序回滚。获取失败的步骤仍承担资源责任时，
   应返回 `retained = true`。用 `nx_hosted_snapshot` 读取主错误 `primary`、
   清理结果 `cleanup`、阶段和剩余前缀 `cursor`。快照不能授权后续并发使用。
4. 外部责任者关闭新工作准入、撤回发布源并排空使用者后，调用
   `nx_hosted_detach`。出现 `NX_LIFECYCLE_DRAINING` 时保持计划和存储不变，
   在安全上下文用同一计划重试撤回。只有回到 `NX_LIFECYCLE_IDLE` 才能释放
   计划或再次接入。撤回不关闭宿主调度器或其他应用拥有的服务。
