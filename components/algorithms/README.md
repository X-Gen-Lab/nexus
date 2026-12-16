# 显式状态的可选算法

应用直接链接所需的 CMake 目标。公共声明位于 `include/nexus/algorithms/`。

| CMake 目标 | 编译范围 |
| --- | --- |
| `Nexus::AlgorithmsCRC` | 软件 CRC。XMODEM 只使用此目标 |
| `Nexus::AlgorithmsEndian` | 字节序转换。FlashDB 的持久记录同时使用此目标和 CRC |
| `Nexus::AlgorithmsNumeric` | Q15/Q31 转换、饱和乘法与限幅 |
| `Nexus::AlgorithmsFilter` | EMA、滑动均值和中值 |
| `Nexus::AlgorithmsPID` | PI／PID 和斜率限制、积分、滤波微分 |
| `Nexus::AlgorithmsCalibration` | 单值仿射标定 |
| `Nexus::AlgorithmsMotion` | 角度、编码器估计与梯形轨迹 |
| `Nexus::AlgorithmsAttitude` | 姿态与所需的仿射标定 |
| `Nexus::Algorithms` | 显式选择完整 C11 scalar profile，包括上述能力、流式统计、分段线性插值及 FIR／SOS |

源码工程和安装后的 Source SDK 使用相同的目标。CRC 和字节序转换都无需数学库。

## 存储、单位与执行

调用方拥有每实例状态、系数和工作区，并串行化状态更新、reset 与生命周期。
只读系数可共享，滤波历史、控制积分和工作区不可共享。输出、工作区与控制／输入
存储按各头文件合同保持分离；这些接口不验证任意无效内存是否可读写。
算法不创建任务、队列、堆、全局时钟或设备访问，不自动接入 factory。

周期用秒或微秒的显式命名表达，PID 的 Ki／Kd 是连续增益，不是已经乘过采样周期
的离散系数。采样节拍、丢样、实际执行器限制、时钟 epoch 切换和故障处置由外层
owner 提供。浮点 profile 要求编译器保留 IEEE 非有限值检查，不能用假定所有输入
均有限的 fast-math 选项重新解释其拒绝合同。

## 已选能力及边界

| 能力 | 当前 profile | 仍由调用方决定 |
| --- | --- | --- |
| 数值 | Q1.15／Q1.31 乘法，最近舍入、半数远离零，端点饱和 | 缩放、单位和定点动态范围 |
| CRC | 显式 8..32 位模型、分段 update／finish，ISO-HDLC／MODBUS／SMBUS 模型 | 线上格式、是否校验和硬件 CRC 选择 |
| 统计 | 双精度 Welford 方差和均方递推，明确总体／样本除数 | 窗口、异常样本规则和测量可信度 |
| 轻量滤波 | EMA、O(1) 补偿求和滑动均值、有界奇数中值窗口 | 采样率、滤波目标和启动时间 |
| FIR／SOS | f32 数据，double 中间量，caller workspace | 系数设计、频率响应、量化和实际预算 |
| 插值 | 一维分段线性，拒绝／夹持／外推三种明确边界 | 标定数据与 Settings／Storage 接入 |
| PID | measurement D、条件积分抗饱和、实际输出回算、track、保输出改参 | plant 稳定性、调参、硬件限制和手自动模式 |
| 标定 | binary32 `(raw-offset)*scale`，溢出拒绝 | 单位、硬件身份、有效期、标定版本与快照发布 |
| 角度 | binary32 弧度归一化至 `[-pi,pi)` | 坐标、旋转方向和大角度精度 |
| 编码器 | 2..2³² 模数、有界展开、相对计数与区间平均速度 | 零点、采样间最大位移、实际 `dt_s` 与失步重建 |
| 轨迹 | 预计算静止到静止梯形／三角形，显式时间求值 | 机械限位、初始状态、跟踪误差、制动和重规划 |
| 姿态 | 逐轴标定、Hamilton 四元数旋转、选定六轴比例互补融合 | 安装、采样配对、初始姿态、gyro bias 与相对 yaw |

portable FIR 的系数顺序是当前样本系数优先；portable SOS 使用传统分母
`1+a1*z^-1+a2*z^-2`，初始化检查归一化实系数二阶节的严格稳定条件。
SOS 每步先写独立工作区，全部成功后才提交活历史；失败可能改变工作区。
这些约定与 CMSIS 的系数顺序或反馈符号不能混用。

PID 的条件积分阻止继续向饱和方向累加；外部限流／限速后的实际执行值可显式回算。
`track` 将积分配平到当前输出并清零 D；所需积分超出限制时拒绝，不能承诺任意
输出都能平滑接管。改参保持最近已算输出，之后的积分和 D 动态仍遵从新参数。
软件算子通过测试不证明某个实际 plant 的闭环稳定性。

## 测量与运动计算

`calibration.h` 的仿射标定只计算单个值；分段标定继续使用已有 `interpolation.h`。
系数来自同一不可变快照，原始输入和每步中间量均须能由 binary32 表示；错误不改变
输出。零比例可表示常量输出，比例符号由产品坐标决定。

`motion.h` 的编码器 tracker 由调用者初始化模数和最大允许位移。最大位移严格小于
半模，首次样本只建立原始计数参考，返回配置的相对位置且速度无效。后续超限、计数
溢出、无效时间和速度溢出均保持历史与输出。它无法识别两次采样间漏掉的整圈；
调用者必须证明采样位移预算，并在时间域中断后显式重建参考。速度是区间平均值，
不是硬件边沿时间。滤波可连接已有 EMA／滤波器。

轨迹规划一次计算加速、匀速、减速三段；短行程自动形成三角形，反向行程保留带符号
速度和加速度。规划使用 double／sqrt 计算阶段时间；普通周期求值只使用 binary32
算术、固定分支和调用者显式 `elapsed_s`，不访问时钟或设备。无法表示的距离／阶段
时间拒绝，结束后精确返回目标和零速度／加速度。`complete` 只描述命令，不证明轴已
到位或已安全停止。加速度在阶段边界不连续，不承诺 jerk 限制、带速度重规划或急停。

上述组件无需 factory 类别、TOML 项、worker 或存储池。
已选库中未引用的函数按既有 section／链接垃圾回收规则裁剪。Task／IRQ 使用者仍须提供自身
的串行访问、FPU 上下文和周期预算；纯计算合同不建立真实 WCET 或机械控制资格。

## 选定六轴姿态

`attitude.h` 提供独立的 vec3 标定、带缩放的四元数归一化、body→world 旋转和六轴
比例互补估计。gyro 输入 rad/s，加速度输入 m/s²；identity 静止时 +Z 是正 specific
force。初始姿态、实际 dt、标定、坐标和样本配对来自应用；无时钟、器件、worker 或堆。
加速度模长超出所选窗口时继续 gyro 积分并显式报告未用加速度校正。每步校正后的旋转
角超过声明上限时拒绝，保留整个状态和输出。

融合使用 binary32 sqrtf／sinf／cosf 的有限计算，不含自动 bias 估计、磁场或外部位置
参考。Yaw 是相对值并会漂移，持续线性加速度也可能偏置 tilt；选定软件算法不证明
任何产品的姿态精度、控制稳定或 WCET。真实 LSM6DSOX 消费可见公开示例仓库
`recipes/control/imu_reference.*`，其参数和策略留在应用。

双线性插值、拟合、重采样和自整定没有占位 API。
存在真实复用需求时，以独立的数值合同、内存预算和参考向量增加。

## 条件 CMSIS-DSP profile

重型后端只有显式调用 `nexus_add_cmsis_dsp()` 或选中其 `Select.cmake` 才验证来源、
定义和编译 target；普通 Algorithms 不携带第三方头或库。
`Nexus::AlgorithmsCMSISDSP` 暴露 Nexus 窄接口，实际调用
`Nexus::CMSISDSP` 中锁定的 upstream f32 dot、FIR、DF1 biquad 和固定 RFFT1024。
详见 [selected profile](cmsis_dsp/README.md)。

`tests/behavior/components/algorithms/common_crc_test.cpp` 单独测试 CRC 目录向量和分段更新。
`common_algorithms_test.cpp` 检验完整算法目标；
`common_motion_test.cpp` 覆盖标定、角度、模数跨界、位置／速度溢出及轨迹边界。
`common_attitude_test.cpp` 覆盖旋转约定、缩放归一化、已知 gyro 轨迹、倾角校正和失败
原子性。
CMSIS 的真实源码与系数／频谱约定由独立 `common_cmsis_dsp_test.cpp` 检验。
主机结果不建立 MCU 周期预算、物理采样精度或控制对象资格。
