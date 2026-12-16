---
id: guides.control-and-smart-devices
type: how-to
audience: consumer
source_language: zh_CN
---

(guides.control-and-smart-devices)=
# 组合控制与智能器件

本指南帮助外部应用选择已有 I/O、算法和器件组件，明确执行者、存储、预算与退出。
本指南的 PWM/ADC 路线是 STM32F407ZGT6 的精确软件参考。
它不替产品选择功率板、控制稳定性、私有 PCB、存储分区或调度，也不建立实板资格。

## 1. 先划分执行与资源

![FIG-34：调用者拥有控制与智能器件的执行及退出](../assets/diagrams/control-smart-devices.svg)

FIG-34 是当前软件组合图。实线表示调用／执行，虚线表示借用或退出责任；不表示
每个应用必须启用全部节点。图源与源码依据见{ref}`图册 <fig-34-control-smart-devices>`。

| 执行路径 | 放置内容 | 不得从该路径推导 |
| --- | --- | --- |
| 普通任务 | 位置环、器件采样、命令校验、参数快照、GUI、协议 service | 调用间隔就是实际采样孔径，或接口可直接从 IRQ 使用 |
| 选定 ADC IRQ | 完整 raw scan、已预算的 compute、完整 duty 组提交 | 能阻塞、写 Flash、运行网络／GUI，或并发修改借用算法状态 |
| 外部维护流程 | Settings 保存、文件耐久、镜像请求／确认、恢复 | 超时撤销持久效果、自动重放或自动重新使能输出 |

1. TOML 选择精确控制器、模式和已审 Board 路线。使用
   [应用配置](app-configuration.md)与 [I/O 执行指南](io-execution.md)，不要在业务中
   复写 SDK 初始化或重新取得同一 controller owner。
2. CMake 选择实际组件 target。依赖库只在明确选择时准备／编译；普通器件 C 库可以
   直接链接。厂商结构和 Handle 不进入业务接口。
3. 为每个实例提供独立状态、缓冲、同一 domain/epoch 的时间与一个执行者。
   启动、命令和清理分别使用有限预算。PowerStage 长期会话的 `base.deadline`
   为 `NX_DEADLINE_NEVER`。跨任务交接使用已有的有界队列或 guard，
   不把普通字段当原子快照。
4. 先按下面的路径完成启停，再接入遥测、GUI、网络和持久化；慢消费者不得延长硬件
   借用或在 IRQ 中调用慢路径。

## 2. 选择控制计算与硬件执行路径

### 在主机上试算一次 Clarke 变换

准备固定提交的源码检出、C11 编译器、CMake 3.31 或更新版本和 Ninja。独立计算
无需 Python、子模块、装配文件或板卡。在空目录分别保存 `CMakeLists.txt` 和 `main.c`。

```cmake
cmake_minimum_required(VERSION 3.31)
project(clarke LANGUAGES C)
add_subdirectory("${NEXUS_SOURCE}/components/control" control EXCLUDE_FROM_ALL)
add_executable(clarke main.c)
target_link_libraries(clarke PRIVATE Nexus::MotorControl)
```

```c
#include "nexus/control/motor.h"

int main(void) {
    const float phase_a[3] = {1.0F, -0.5F, -0.5F};
    nx_motor_ab_t ab;
    return nx_motor_clarke(phase_a, &ab) != NX_SUCCESS ||
           !(ab.alpha > 0.99999F && ab.alpha < 1.00001F &&
             ab.beta > -0.00001F && ab.beta < 0.00001F);
}
```

从应用目录运行以下命令，将 `NEXUS_SOURCE` 换成源码根目录的绝对路径。

```sh
cmake -S . -B build/clarke -G Ninja -DNEXUS_SOURCE=/absolute/path/to/nexus
cmake --build build/clarke --parallel 2
./build/clarke/clarke
```

退出码 0 表示变换结果在预期的 (1, 0) A 附近。将第一相改为 `0.0F` 后重建，
程序应返回非零值。恢复输入后复验。使用[已校验的 Source SDK](use-source-sdk.md)
时，选含控制组件的包，改用 `<prefix>/share/nexus/src`，在新构建目录传入
`-DNEXUS_EXPECTED_SOURCE_REVISION=<commit>`，保留 Python 3.11 或更新版本供校验。
版本或文件校验失败时更换完整包。试算结束后可删除 `build/clarke`。

需要显式接入 `components/algorithms` 时先引入它，Control 也可自动引入该目录。
仅链接所需的[组件目标](../../components/control/README.md)。调用 Axis 函数的
Drive 应用显式链接 `Nexus::AxisControl`。固定相分流选 `Nexus::ModulationPhase`，
单母线分流选 `Nexus::ModulationBus`，需要两条路径的分派才选
`Nexus::ModulationControl`。未使用的规划器无需为固定拓扑编译。

### 从单轴计算接到双轴应用

1. 先读 [FOC 消费者](../../cmake/package/verification/foc_control/main.c)。
   在 Native 用合成输入走一轮 Axis、Drive、Current、Motor、Modulation 和最终
   电压回算。调整 Axis 的 `current_limit_a` 后检查目标和下游限幅，保留独立的
   Motor 电流矢量上限及实测相电流上限。
2. 接入一轴时，先固定电流标定、相序、机械侧、角度、母线和同域时间。按
   [执行顺序](../explanation/motor-control.md)分开 Task、IRQ 和退出。改频率先改
   装配的载波周期，从生成事实复核 `nominal_period_us`、反馈分频、PI、采样窗口、
   控制预算和命令有效期。任一约束不满足就拒绝启动。
3. 第二轴使用独立参数、状态、队列、会话和故障记录。共享 ADC 或 IRQ 只使用
   一个域，核对两个最坏到达时刻、串行执行和共同退出。分别注入单轴无效样本、
   任务停更及共享时钟失效，检查故障范围和源撤回，再考虑产品联调。

迁移已有代码见[升级应用](../development/roadmap.md)。字段、错误与调用限制见
[电机与轴 API](../reference/api/components/control.md)。

### 任务位置组合

任务位置环使用独立 encoder、计数展开、标定、轨迹、PID 和 PWM group。输入包含
单位、sequence、epoch、有效期及完整参数 revision。轨迹 READY 只表示命令计算
完成，不表示机构到位；新位置范围同时约束当前测量与仍在保持的目标。参数在一个
周期边界整体切换，保存只在控制源已退出后显式执行。

编码器软件观察时间不等于边沿时间。有界计数展开依赖产品证明的最大单步位移，不能
补回漏掉的完整圈数。位置环遵守公共 encoder/waveform 的任务上下文，不作为 IRQ
电流环使用。具体 API 见[算法](../reference/api/components/algorithms.md)。

### 耦合采样与电驱会话

需要统一 PWM/ADC 硬件节拍时，选择一个独立 `pwm_adc` controller，不能再分别占用
同一 TIM8、ADC 共享域或 DMA。模式的接口和状态分离：

| 模式 | 用途 | 调用者责任 |
| --- | --- | --- |
| `finite-regular-dma` | 固定 duty 的有限采样窗口 | request、duty 和 DMA 可达 samples 保持至 acquire 观察 SETTLED；显式推进 service |
| `injected-control` | 有有限生命周期的 IRQ compute session | 固定 raw scan／完整 duty 数量，独占借用 context，并证明 IRQ 与 compute 预算 |
| `injected-power-stage` | 完整输出与采样计划。采集两路或三路相电流，或每载波采集两次母线分流电流。母线电压和编码器按路线选用 | 长期 session；有限启动预算；显式共享 domain；证明标定、偏斜、命令时效与最终退出 |

`injected-control` 参考固定 timer 为 1 MHz。配置校验 trigger、conversion、最大 IRQ 延迟、compute
与 commit 窗口，并包含明确量化裕量。该校验不测量物理 WCET。ADC IRQ callback
不能保存临时 scan/output 指针，也不能调用 task-only I/O、OS、文件或网络。给快环
更新目标时，只通过另一个有独立同步合同的有界消息对象交接；不能逐字段修改已借用
的 PID／session。详细公式、精确引脚与退出见
[耦合 owner](../../soc/stm32/stm32f4/drivers/pwm_adc/README.md)。

PowerStage 的 `control.toml` 保留边沿对齐 TIM8、ADC1 四个顺序 rank 和 TIM4
参考。其他维护配置可省去必需的母线／编码器，或让两轴的独立 ADC 共享 common
和 IRQ。`sample_at` 是计划
触发参考，`angle_at`／`observed_at` 是软件观察，`planned_apply_at` 是预期更新边界。
顺序采样有明确偏斜；独立 ADC 共享域不等于单轴同时采样或同 ADC 时分。
`center.toml` 使用专用中心对齐路线与更新 IRQ，仅开放下降段采集；边沿路线不会
静默切换，规划器必须使用 provider 给出的采集槽。
`pair.toml` 选择独占共同域的 ADC1／ADC2 同时采样；`tdm.toml` 则由固定半载波
相差的 TIM8／TIM1 双会话时分使用 ADC1。它们是各自经审核的配置，不能任意
叠加；时分模式要求共同启动并拒绝运行中加入。
`dc.toml` 使用单路 DC-link 电流与每载波两个有效矢量，只开放无相移边沿对齐。
应用显式提供合法非零首计划与完整 context 内的 DC descriptor；中性首计划和
没有可观测窗口的零电压退化不被接受。不要混用该电流来源与独立母线电压。
触发、deadtime、AFE 稳定和提交预算的权威说明见
[电驱参考](../../soc/stm32/stm32f4/drivers/pwm_adc/README.md#电驱完整软件参考injected-power-stage)。

`nx_power_stage_prepare` 的 `startup_deadline` 单独约束启动；非阻塞长期 session
仍须显式 stop／service，并保持全部 context 至 acquire 观察 SETTLED。
运动命令有效期与硬件会话寿命分别管理，不能通过改写借用存储续期。尚未核验功率板、
电流比例、机械参考或电角偏置的外部工程必须拒绝激励；软件参考数值不作为实物默认值。

当前数值、模型和链接结果不建立实际电机稳定性、功率保护、调参或物理性能资格。

## 3. 为每个器件保留事实边界

| 需求 | 选定组件 | 接入前必须补齐 |
| --- | --- | --- |
| 绝对角度 | `Nexus::AS5047P` | mode 1／MSB／速率与 CS setup、hold、inactive 时序；原始角度校准 |
| 电源监测 | `Nexus::INA226` | 分流电阻、量程、校准、触发与 ready；不是快速相电流 ADC |
| 六轴采样 | `Nexus::LSM6DSOX` 及 I2C/SPI adapter | 实际地址／电气、样本配对、FIFO overrun、timestamp 映射、标定与安装坐标 |
| 相对姿态 | `Nexus::AlgorithmsAttitude` 的 `attitude.h` | SI 单位、连续 dt、初始姿态与质量窗口；无外部参考时 yaw 会漂移 |
| 非导出签名 | `Nexus::ATECC608B`、`Nexus::IOP256Signer` | 已 provision/锁定的精确 B 器件与 slot、wake/delay 和有限操作 scope |

器件方法成功只建立各自数字合同。AS5047P 的两帧流水线不能取旧响应冒充当前角度；
普通 SPI endpoint 的存在也不证明 CS 纳秒约束。LSM6DSOX 的 DIRECT 与 FIFO 各有
数据含义，不把分离 tagged 记录强行配成同一采样。选定 P256 API 不导出私钥、不做
provisioning，也没有因此完成 TLS opaque-key 集成。精确模式、单位和失败责任见
[器件参考](../reference/api/components/devices.md)。

## 4. 接入界面、通信与持久化

从控制路径复制带有效性、时间来源和参数版本的观察，再由普通执行者处理：

- CANopen OD 是原始 staging；NMT Operational 和 SDO/PDO 写入都不是产品命令
  授权。外层检查完整命令后再交给控制 owner。协议 reset／overrun 关闭准入，不重置
  MCU，也不重放旧目标。
- ESP-AT 复用已有 UARTByteStream。显式推进 UART service 与模块 service；复制
  写入成功不等于线上完成，`SEND OK` 不等于 peer 收到。CLOSED 后先真实恢复模块／
  UART 边界，再重新 configure；TLS 信任、时间和熵保持外部策略。
- LittleFS／FatFs 用固定块 `read_at`／`append` 处理文件，无 VFS 或全局句柄池。
  失败时的 prefix 不证明耐久，也不授权重放；close/unmount 失败保持原 volume 和
  workspace。远端 ACK、重复消除、retention 与断网队列归外部产品。
- MCUboot overwrite-only 与 scratch swap 分开选择。TEST 后由产品核对运行镜像和
  健康结果，再显式 confirm；没有确认就重启可触发选定 revert。共享布局文件拥有
  Flash 几何，不能把参考地址直接复制进已有产品分区。

详细合同见[协议与字节会话](../reference/api/components/protocols/streams.md)、
[存储服务](../reference/api/components/services.md)与
[MCUboot](../reference/api/components/protocols/boot.md)。

## 5. 按责任退出

1. 关闭新目标、UI 命令和网络准入，停止产生新的快照／请求。
2. 在各自 executor 调用 stop/service，等待真实硬件源、IRQ callback 与接受的
   request 退出。失败保持原 instance、buffer、callback 和恢复责任；不直接清零状态。
3. acquire 观察 SETTLED 后才结束对应借用；另外会合 observer、widget、协议与外部
   调用者。输出抑制和引用退出分别判断。
4. 先退出产品界面和网络，再关闭显示、触摸和 UART stream，最后释放总线及平台资源。
5. 持久化或 Flash 操作失败可能已有效果。按原 owner 合同恢复并核对实际状态，不能
   通过重新初始化软件或延长 deadline 抹去责任。

## 验证硬件接口组合

在完成[依赖准备](source-checkout.md)的仓库根目录执行 `python -m unittest tests.integration.products.test_chassis`。它检查 STM32F407ZGT6 软件装配与独立应用的构建。该应用使用 FreeRTOS 静态任务、TIM8 编码器、TIM3 零占空比 PWM、ADC1 单次采样和 USART1 诊断。配置失败时先核对装配授权和资源冲突。

仓内 `tests/integration/assemblies/` 下的 `f407_pwm_adc`、`f407_pwm_adc_loop` 和 `f407_power_stage` 分别验证选定模式的静态绑定与 ARM 链接。实板执行和运动控制资格须另行验证。
