# ESP-IDF 托管的 FreeRTOS

ESP-IDF 6.0 在调用 `app_main` 前启动调度器。应用从正在运行的任务直接创建
静态对象。`nx_os_run` 和 `nx_task_discard_before_scheduler` 拒绝接管调度器；
暂停调度期间和本地中断屏蔽期间拒绝普通任务调用。使用 IDF 默认内核
（包括双核运行），不选择实验性的 `CONFIG_FREERTOS_SMP` 上游内核。
组件只引入 `os/include` 与 `os/esp_idf/include`。后者复用静态布局和通知接口，
避免在编译搜索路径中引入 Cortex-M 的 `FreeRTOSConfig.h`。

- 通过 [Hosted](../../platform/hosted/README.md) 绑定静态资源计划，使用
  `nx_idf_hosted_check` 检查运行上下文。诊断调用 `nx_idf_context` 读取 ISR、
  屏蔽、调度器状态和当前 CPU。任务迁移后该采样不能作为亲和性保证。
- 普通任务允许调度器选核。`nexus/os/esp_idf.h` 提供
  `nx_idf_task_start_pinned` 和 `nx_idf_permanent_task_start_pinned`，末参数为
  启用的 CPU 编号。单核配置只接受 0，核绑定在静态创建时生效。
- 栈与队列存储、静态控制块都由调用者提供，范围限制在片内 DRAM。
  `NX_OS_STACK_DEFINE` 按字节声明对齐栈，传入实际 `sizeof`。适配器以
  `configMINIMAL_STACK_SIZE` 为下限。应用须另计 TLS、端口上下文和实际栈峰值。
  IDF 自身的后台任务、动态分配与组件预算由应用单独核算。
- 任务返回后发送完成信号并自行挂起。IDF 删除任一核上仍在运行的任务时会延迟
  回收，因此唯一外部 joiner 还要确认 `eTaskGetState` 为 `eSuspended` 才执行
  同步删除。超时保留所有引用，允许重试。不得从适配器外暂停、恢复或删除任务。
- 每个 channel 持有一个静态互斥量，覆盖关闭、非阻塞队列操作、等待登记和唤醒。
  IDF 的调度暂停只影响本核。调用者的 deadline 约束准入和等待，退出时必须
  重新取得互斥量并完成摘链，实际返回可能晚于 deadline。销毁前由外部责任者
  完成所有调用的会合。
- 仅限允许调用 FreeRTOS FromISR API 且缓存开启的 IDF C 中断处理程序发布。
  上下文查询只能识别 ISR，注册方须保证中断等级和内存可访问性。高优先级汇编
  中断和需要缓存关闭期间执行的处理程序不适用。销毁通知前先撤回并排空所有发布源。

主机模型覆盖调度器归属、跨核删除窗口、内存准入、互斥量创建失败与关闭排空。
模型没有执行目标调度器，也不证明物理中断时序。
