# 显式执行的电机与轴控制

本目录提供可选 C11 控制组件。调用者拥有每个实例的参数、历史、时间和执行者；
组件不创建任务、堆、设备注册表或全局时钟，也不直接操作厂商 SDK。

[独立接入](../../docs/guides/control-and-smart-devices.md)从一次 Clarke 变换开始。
[控制架构与 FIG-35](../../docs/explanation/motor-control.md)区分算法决策、应用桥、
唯一硬件 owner 及最终退出。公共头定义字段与失败合同。

| 入口 | 责任 | 调用者仍负责 |
| --- | --- | --- |
| [`Nexus::MotorControl`](motor/README.md) | 有感电流计算、独立电压决策、固定调制入口、校准候选及算法故障 | 真实测量、选定调制与采样计划、硬件提交和完整退出 |
| [`Nexus::AxisControl`](axis/README.md) | 命令准入、速度／位置级联、参考采用与参数切换 | 执行节拍、机械侧换算、授权与设备恢复 |
| [`Nexus::CurrentControl`](current/README.md) | 标定身份、电流换算、观测检查和拓扑重构 | 来源、零电流依据、采样偏差和周期关联 |
| [`Nexus::ModulationControl`](modulation/README.md) | 整载波脉冲、采样窗口和最终量化电压 | 完整硬件映射、模拟建立与实际执行预算 |
| [`Nexus::DriveControl`](drive/README.md) | 有界参考、连续反馈分频、独立 inhibit 和共母线预算计算 | 队列存储、执行者、参数身份、限幅实施和硬件保护 |

五项装配 ID 与 target 的对应关系见[组件目录](../catalog.json)。固定采样拓扑可在
CMake 直接选 `Nexus::ModulationPhase` 或 `Nexus::ModulationBus`。可运行的公共
组合见 [FOC 消费者](../../cmake/package/verification/foc_control/README.md)。

文档、测试和验证工程的链接按完整源码检出编写。使用已安装 SDK 时，按 SDK
manifest 中的 source commit 检出同版本的 `X-Gen-Lab/nexus` 再阅读这些内容。

## 数值与并发前提

浮点阈值和量化按 binary32、就近舍入、渐进下溢核验。保留表达式的运算顺序，
不要启用 fast-math、FTZ 或 DAZ。部署时核对编译选项和执行上下文的浮点模式。
例如接近电流上限的 dq 矢量，即使其浮点模长舍入后恰好等于上限，实际平方和
仍可能超限。传感器和电压预算还需计入量化与测量误差。

算法决策、输出暂存、硬件采用和机械结果分别观察。控制组件的成功返回不证明
功率级已经采用输出，也不证明机构已经停止。底层请求和 callback 的借用仍以
provider 的最终退出为准；不能通过清零算法状态解除它们。

`nx_motor_voltage_step` 不生成 duty，适合将电压交给选定的联合调制／采样规划。
`nx_motor_step` 保留固定共模调制入口。每周期选择其中一条路径，最终量化电压
只对匹配周期 tracking 一次；提交失败后关闭准入并沿真实 provider 完成退出。

Current 保留实测与重构来源，两相重构后的三相和不能用于独立诊断。Modulation
联合输出脉宽、起点与采样计划；provider 必须完整映射或拒绝。纯 C 规划支持
某种拓扑、中心对齐或相移，不代表所选 MCU mapper 和功率板已具备该模式。

任务与 IRQ 不得同时逐字段修改同一个实例。跨上下文交接由应用已有的有界
queue／guard 或具有独立同步合同的对象负责。参数按完整 revision 切换，停机、
清故障和重新使能分别执行。

Drive 提供类型明确的 caller-backed SPSC，不创建任务或分配队列。参考接纳与
快环采用分别记录；连续反馈保留真实时间区间及快环覆盖，溢出锁存故障。遥测
另用可丢对象。共母线消费／回生预算只是限幅计算，不替代实际保护或机械策略。

通用数学继续复用 `../algorithms`；PWM、ADC、角度源、门极与 IRQ 由唯一硬件
provider 管理。底盘协调、升降承重、机械抱闸和整机动作属于外部应用。完整示例
保存在 `X-Gen-Lab/nexus-examples`，物理 HIL 与实时性能仍需精确设备执行。

本轮硬件接入限于 STM32F4；GD32F470 与其他非 F4 provider 延后。公共组件不加入
厂商分支，但只有实际第二实现与消费者通过后，才声明跨厂商复用已经验证。
