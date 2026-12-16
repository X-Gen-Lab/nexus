---
id: explanation.motor-control
type: explanation
audience: consumer
source_language: zh_CN
---

(explanation.motor-control)=
# 电机计算、轴目标与硬件执行

Nexus 将电机计算、轴目标和硬件执行分别交给可选 C11 组件、外部应用桥和唯一
provider。本文说明当前软件合同及其成本，不把软件参考配置授予任何功率板、
电机或物理控制资格。

[独立接入](../guides/control-and-smart-devices.md)从主机计算开始。
[公共 API](../reference/api/components/control.md)定义各步骤的输入、输出和错误。
本页的硬件参考限定为 STM32F407ZGT6。其他料号、路由和功率板须单独验证。

![FIG-35：电机与轴控制的调用和退出责任](../assets/diagrams/motor-control.svg)

FIG-35 表达当前可选组合：实线是显式调用或数据交付，虚线是借用和退出责任。
图不要求应用启用全部节点；精确 F407ZG 参考、源路径和边界见
{ref}`图册 <fig-35-motor-control>`。

## 由谁计算，由谁执行

| 边界 | 拥有的内容 | 外部应用仍负责 |
| --- | --- | --- |
| `Nexus::MotorControl` | 有感电流计算、坐标变换、限制、调制计划及零偏候选 | 校准后的相电流、角度来源、电机参数和硬件提交 |
| `Nexus::AxisControl` | 目标准入、速度／位置参考、参数 revision 与软件采用事实 | 执行节拍、机械侧、命令授权和机构恢复 |
| `Nexus::CurrentControl` | 标定身份、物理电流换算、实测／重构来源及观测检查 | 原始来源、零电流依据、周期关联和误差预算 |
| `Nexus::ModulationControl` | 整周期脉冲、有效采样窗口和最终量化电压 | 硬件完整映射、实际模拟建立及 WCET |
| `Nexus::DriveControl` | 有界参考交接、连续反馈分频、独立 inhibit 与可选功率预算计算 | 存储容量、执行者、完整控制组合和硬件保护 |
| `Nexus::IOPowerStage` | session、raw 观察、完整 tick 输出和退出合同 | 完整 callback context、校准桥和有限操作预算 |
| F4 provider | 所选 TIM、ADC、可选角度观察、IRQ 与共享域的生命周期 | 经审核的板级授权、供电、模拟前端和功率能力 |

组件不创建堆、任务、全局时钟或电机注册表。控制数学不包含 HAL；provider 使用私有
厂商类型和经审核的硬件操作。组件 target 仅在被明确链接时进入镜像，实例状态由
调用者提供，未选模式不承担其最大缓冲与运行状态。

| 执行入口 | 合法上下文与推进 |
| --- | --- |
| Axis 命令、参数、step 与停止 | 同一个 Task 执行者；位置规划不进入 ADC IRQ |
| Motor step 与数学函数 | 单一执行者的 Task 或选定 IRQ，满足自身计算预算 |
| PowerStage prepare／start／service／stop | 同一个 privileged、未屏蔽的 Task；显式推进 |
| PowerStage compute | 仅选定 ADC IRQ；不等待 Task、不保存临时指针 |

## 一份决定不等于一个物理结果

应用分别保留原始请求、受约束参考、软件采用、输出计划和测量。Axis 的
`adopted_at` 描述其执行者采用目标的时刻。Motor 只在固定调制入口同时返回归一化
duty 和计划电压。
provider 接受完整 shadow 组，也不证明对应物理边沿已经发生。

`nx_motor_voltage_step` 单独产生电流环电压决策，不生成 duty，由选定调制器联合
决定开关和采样计划。`nx_motor_step` 保留固定 min/max 共模调制入口；调用者仍须
验证所选硬件窗口。两种入口共用数值与故障合同，不在同一周期先后推进同一实例。

位置、速度、电流、机械角、电角和转矩不能混用。齿比、编码器计数倍率、方向和极对数
分别有明确来源。应用桥将 Axis 选定机械侧的角度和速度换算为 Motor 要求的转子
机械侧，再由电机计算应用极对数；电流参考的单位是 A，不按齿比折算。没有核验转矩
常数与电流约定时，安培目标不能改名为转矩反馈。

### 一次有感 PMSM 电流计算

按 [Motor 实现](../../components/control/motor/src/motor.c)的符号约定，
以转子机械角和速度推算采样与输出两处的电角，分别用于 Park 和逆 Park。
下式中 `p` 是极对数，`t` 相对角度观察的有符号差值用秒表示。Clarke 变换
保留幅值。首次积分使用标称周期，随后用相邻采样的真实间隔 `dt`。

```text
theta(t) = wrap(p * (theta_m + omega_m * t) + offset)
alpha = (2 * ia - ib - ic) / 3
beta  = (ib - ic) / sqrt(3)
d =  alpha * cos(theta) + beta * sin(theta)
q = -alpha * sin(theta) + beta * cos(theta)
```

对 d、q 两轴分别计算误差 `e = reference - measured`，
用上周期积分 `I` 计算 `J = clamp(I + ki * e * dt)`，得到电压请求 `u = kp * e + J`。
对整个矢量按比例缩至 `Vbus * maximum_modulation / sqrt(3)` 以内。
固定调制入口再将该半径乘以 `1 - 2 * minimum_duty`。独立电压入口把
占空比留白交给后续规划器，避免重复扣除。

最终积分为 `I_next = clamp(J + anti_windup_per_s * dt * (v - u))`。
两处 clamp 均使用 `integral_limit_v`。没有额外调制约束时，`v` 为内部限幅电压。
若联合规划改变电压，按输出角将量化电压转回 dq，作为 `v` 对最新周期跟踪一次。
Motor 保留内部回算在限幅前的结果，跟踪时先加上电压差修正，再做最终限幅。
下一步成功后旧周期的跟踪机会失效。计划电压不包含实际开关压降，不能代替电压测量。

## 采样、观察与计划输出分别计时

Motor 输入区分 `sample_time_us`、`angle_time_us`、`observed_at_us` 和
`apply_time_us`。角度可以在采样之后、观察之前取得，随后在明确误差预算内向采样
时刻回投影或向输出时刻预测。预测使用调用者提供的有效机械速度；软件读取时刻
不自动成为采样孔径。

当前 F407ZG `injected-power-stage` 维护下列软件配置。文件名的 single／dual
表示轴数，不表示分流拓扑：

| 配置 | 选定采集与资源 | 边界 |
| --- | --- | --- |
| [control.toml](../../tests/integration/assemblies/f407_power_stage/control.toml) | TIM8、ADC1 三相加母线顺序 rank、TIM4 | 原始三相不是同时采样 |
| [single.toml](../../tests/integration/assemblies/f407_power_stage/single.toml) | 单轴、ADC1 两路相电流，无必需母线／编码器 | 角度和母线必须由有效的独立来源提供 |
| [dual.toml](../../tests/integration/assemblies/f407_power_stage/dual.toml) | TIM8／ADC1 与 TIM1／ADC2，各自顺序采集；共享 common／IRQ | 不是同 ADC 时分或单轴双 ADC 同时采样 |
| [pair.toml](../../tests/integration/assemblies/f407_power_stage/pair.toml) | 单轴 ADC1＋ADC2 injected simultaneous，各一 rank、相同采样配置 | 独占共同域；无必需母线／编码器，不与独立 ADC2 轴混用 |
| [center.toml](../../tests/integration/assemblies/f407_power_stage/center.toml) | TIM8 完整载波、下降段 CC4、更新 IRQ 门控 | 专用 center 路线；不推导双轴中心对齐或任意脉冲相移 |
| [tdm.toml](../../tests/integration/assemblies/f407_power_stage/tdm.toml) | TIM8／TIM1 两轴中心对齐、相差半载波，共用 ADC1 | 固定双会话共同启动与显式容差；不与 simultaneous pair 组合，也不支持运行中加入 |
| [dc.toml](../../tests/integration/assemblies/f407_power_stage/dc.toml) | 单轴 ADC1 单路母线分流、边沿对齐、每载波两次有效矢量采集 | 无脉冲相移；必须提供合法非零首计划，零电压退化不产生可观测窗口 |
| [fast.toml](../../tests/integration/assemblies/f407_power_stage/fast.toml) | 20 kHz 载波与声明预算 | 配置与链接不证明实际 WCET 或物理运行 |

以 `fast.toml` 为例，50 µs 周期内在第 30 µs 计划触发，声明的 IRQ 延迟和
计算预算分别为 2 µs 和 5 µs。可用时间还要扣除完整转换和提交保护，按
[硬件执行合同](../../soc/stm32/stm32f4/drivers/pwm_adc/README.md)核对严格截止边界。
不能将 50 µs 全部分给控制计算，也不能直接套用 `control.toml` 的 1 kHz 参数。
测量时计入高优先级打断、临界区、总线争用、浮点上下文和数学库，分别核对最坏
响应、栈与长期占用。主机平均耗时和链接器栈预留均无法证明这些上界。

`current_phase_mask` 标识真正测量的逻辑相位，未选槽填零不成为测量。只有
`bus_valid`／`encoder_valid` 为真时，才能消费相应字段。`sample_at` 是计划触发
参考，`trigger_ticks` 保留细粒度载波坐标。状态中的 `scan_span_us` 是从一次计划
触发到完整结果就绪的上界，包含注入触发延迟。`control.toml` 的四个顺序 rank
共用一次触发，在 21 MHz ADC 和 84 MHz APB2 下向上取整为 4 µs。
应用组合说明采样偏差与角度估计的适用范围，不靠重写时间戳伪造同步。

DC-link profile 的相电流 count／mask 为零，`dc` 提供同一已采用计划的两个原始
母线电流码、开关矢量和计划采集坐标。回调样本的 `scan_span_us` 在单次上界上
加两次触发的时间差。计划坐标仍不是实测模拟孔径，应用按有界组时序换算。
独立母线电压来源与母线分流电流是不同测量。

有效窗口同时受 duty、deadtime、模拟稳定时间、转换、IRQ 延迟、compute 和提交
预算约束。调制器的数学余量不能代替 provider 的窗口检查，更不能证明真实模拟
稳定时间。所选 provider 必须明确其完整映射能力，不能从数学规划推导中心对齐、
多 ADC 同时采样、单分流或无感换相的硬件支持。

## 电流观测和调制共同规划

Current 接收明确身份与 revision 的标定，把逻辑相位原始码换算为 A。独立测量的
三相可以检查相电流和。从两相重构第三相只在实数运算下保证零和。比如测得
1 A 与 `2^-25` A 时，binary32 重构值舍入为 −1 A，三相仍有 `2^-25` A 残差。
Motor 的数值容差须覆盖舍入误差，重构后的三相和无法独立诊断传感器。
单分流还必须关联同一已采用计划中的两个有效开关矢量。饱和、无效
窗口、过大孔径偏差或标定身份不匹配都不能产生有效电流。

时序明确分为 `NX_CURRENT_APERTURES_EXPLICIT` 和 `NX_CURRENT_APERTURES_BOUNDED`。
前者使用真实孔径，后者保留合格的组参考与正偏差上界，不读取或填造逐相孔径。
仅知道计划触发和 scan span 时使用后者，不能将软件时间代理升级为实测同时采样。

Modulation 用整载波 tick 坐标共同确定脉宽、起点、采样窗口和最终理想平均电压。
模拟恢复、采样保持、ADC 占用和 CPU 提交分别预算；没有有效窗口就拒绝，输出
保持不变。可选固定相移只是一种规划候选，实际 provider 必须完整映射脉冲起点
与采样安排，不得只取 duty 或重新静默裁剪。

选定 provider 给出可用采集槽，规划器还要求触发、完整结果及 rearm 都留在该槽。
例如中心参考只开放下降段，不能选中数学上可观测但硬件未开放的上升段。

纯 C 规划的中心对齐、双／单分流能力不自动授予对应 F4 硬件模式。具体器件、
路线、capture profile、提交方式及验证范围仍由所选 provider 决定。

选定 F4 DC-link mapper 只接受边沿对齐、无相移的完整脉冲。首计划必须显式包含
两个独立有效矢量；中性等 duty 不能建立采样。初始与后续 DC descriptor 均位于
声明的完整会话 context 内，不能指向 callback 栈；provider 验证后复制，不保留
临时计划指针。规划器对没有可观测窗口的零电压等退化请求返回
`NX_ERROR_UNSUPPORTED`，不发布部分计划。provider 对非法首计划（包括中性等
duty）返回 `NX_ERROR_INVALID`，拒绝借用且不启动会话；两者不是同一种失败。
不能靠虚构电流或隐含激励维持运行。固定相移仍只是规划候选，没有对应 mapper
就不开放。

## 三种期限保持独立

1. 外部命令有效期决定旧运动参考还能否使用，重复帧和心跳不自动续期。
2. PowerStage 用单独的 `startup_deadline` 约束启动；非阻塞长期 session 的
   `base.deadline` 为 `NX_DEADLINE_NEVER`，运行直到显式停止或故障。
3. service、清理尝试和维护使用各自有界执行；超时不能撤销借用或证明已经断能。

Task 通过显式 service 推进启动及最终排空；选定 ADC IRQ 只执行有界 callback。
任务不得逐字段改动被 IRQ 借用的算法状态。跨上下文目标与参数通过已有有界对象
交接，普通结构体复制不构成同步协议。软件只能在 callback 返回后检测其超预算，
不能用 deadline 抢占一个不返回的计算。

## 参考、连续反馈和遥测各有通道

Drive 使用调用者提供的固定容量 SPSC：一个 Task 发布完整有限参考，一个快环
执行者每步最多采用一条。队列满时拒绝，原始 receipt 不随排队刷新。独立 inhibit
不等待参考队列空间；真正的硬件抑制和退出仍由 provider 完成。

Drive 的参数 revision 标识停机初始化的 Motor profile，与 Axis 参数 revision
分别管理。生产者只能交付完整记录，不能访问 IRQ 正在借用的 Motor 或 Drive。
参考接纳、快环采用、输出 staged 和物理结果分别观察。

反馈分频保留实际区间和快环覆盖，丢周期、区间断裂或队列溢出锁存故障，不能靠
读取旧记录或重编 sequence 修复。`accepted_iq_a` 是某个 generation 采用的参考，
不是实测电流；下游 tracking 必须匹配原 Axis 决策，不能回算到更新的决策。
可丢遥测使用独立对象，不参与连续控制反馈的资格判断。

共母线预算计算分别限制消费与回生功率，不假定两轴相抵消。它只计算缩放；产品
提供带有效期的预算、实施限幅并反馈下游采用。供电吸收能力、制动硬件和机械
停车仍需实际证明，软件预算不充当快速过压／过流保护。

## 标定资格与参数采用

偏置、AFE 增益／方向、相序、编码器方向和电角偏移分别建立来源。稳定偏置、零
PWM 或输出关闭不能单独证明零电流。Current 的标定身份和 revision 只检查匹配，
不认证硬件，也不自行写存储或授予激励。外部组合默认未投入运行，必须先核对
实际传感链、电机与参数身份。

运动参考运行中交接；Motor profile 和标定在退出并会合后重新初始化。Axis 按其
公共合同独立采用参数 revision，不能将其版本号当作 Drive 的停机 profile 版本。
持久化由普通维护路径处理；F407 控制期间不因此获得未审核的内部 Flash 写擦资格。

## 每轴状态与共享硬件域

每轴分别拥有算法、会话、参数和故障。配置中的显式 `domain` 把共同 ADC 设置、
门钟和 IRQ 交给一个静态 owner。Factory 只返回既有 face，不创建第二个 owner。
当前独立 ADC 共享域检查共同配置和串行计算预算；它没有合成动态调度器。

同 ADC 时分参考由共同域明确持有当前 capture owner。两会话先完成接纳与准备，
再按完整载波的固定半周期偏移启动；每个时隙覆盖转换、IRQ、计算和重新装载。
公共 ADC IRQ 只分发给已发布 owner，不能按当前寄存器猜测归属。单轴退出不
撤回另一轴已获得的时隙。来源不再可信时关闭共同域准入。启动容差与物理周期
仍需实板验证。

共享域及其成员的生命周期操作使用同一个普通上下文执行者，或由应用显式共同
串行化；不能从每个 face 各自串行推导跨 Task 并发启停。快环保持其单一执行者，
平台不为此添加隐藏 OS 锁。

停止一轴先抑制其输出、撤回采集与回调，再移除其发布资格。其他成员仍运行时，
不能复位共同 ADC 或 detach 整个 IRQ。最后一轴退出后才归还共同效果；恢复失败
保留逐项 receipt。共同模式不再可信时，所有受影响成员关闭准入并抑制输出。

## 故障与退出沿着原 owner 完成

计算错误、角度过期、非法采样或完整输出失败关闭相应准入。Motor 算法故障不能
替代硬件抑制；应用仍按 PowerStage 合同 stop／service。输出关闭后，session 和
全部 context 仍保留到 acquire 观察 `SETTLED`。退出失败保持 `QUARANTINED`，
不能清零状态后复用，也不能用恢复同一个 epoch 数值伪装新会话。

受控减速依赖仍有效的反馈、供电和能量处理。硬件 stop 是输出与源撤回，不是机械
减速或功率隔离。升降承重、抱闸、机械回零和整机重新启动条件属于外部应用；电角
偏置、编码器参考和机械零位分别建立有效性。

| 现象 | 优先核对 | 处理边界 |
| --- | --- | --- |
| 首计划被拒绝 | 拓扑、完整 context、采样槽、脉冲起点及有效矢量 | 核实请求是否被接纳。未借用时修正输入，已借用时沿原会话退出 |
| 计算无窗口或提交失败 | 当前采样所属计划、下一整组脉冲、预算与周期序号 | 禁止重跑已推进的积分，锁存故障并撤回硬件 |
| 外环失联或命令超期 | 原始接收时刻、有效期、连续反馈、供能 | 只有反馈等条件仍满足时才执行受控停止，不用心跳续期 |
| 停止后仍忙 | session 状态、IRQ 发布与共同域剩余成员 | 关闭新命令，继续显式 service，保留存储直至结清并会合所有使用者 |

## 怎样判读软件证据

[FOC 消费者](../../cmake/package/verification/foc_control/README.md)在 Native 组合
计算，在 STM32F407VET6 链接相同调用。[F407ZG 装配入口](../../tests/integration/assemblies/f407_power_stage/main.c)
检查硬件接口和绑定。两者均不启动真实电驱会话。

外部示例仓库 `X-Gen-Lab/nexus-examples` 在 `1fbbdc0a` 锁定平台 `7272b642`，
当时的 `recipes/control/motor_drive` 使用本地 `mc_*`。迁移后须按新锁定版本
复验单轴和 `dual_motor_drive` 双轴组合，以及 `differential_drive`、`servo_axis`
和 `lift_axis` 的产品策略。双轮直流模型和双 PMSM 模型的误差、负载与适用范围
分别记录。

物理 HIL 为 `not_executed`。无感控制、单分流相移硬件映射、TDM 运行中加入及
未列出的拓扑组合均未开放。软件结果不授予功率板激励、硬实时或发行资格。
