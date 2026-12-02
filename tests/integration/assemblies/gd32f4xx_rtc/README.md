# GD32F470ZGT6 保留日历

本目录是仓内 GD32F470ZGT6 生产 SoC 包的保留日历软件参考装配。公开入口为 Nexus 的 `rtc:adopt-retained`、`nx_factory_rtc_ref`、`nx_rtc_port_read`、`nx_rtc_port_set` 和 `nx_rtc_port_stop`。板级配置要求 32.768 kHz LXTAL 晶体，系统保持 IRC16M 和 TIMER1。运行软件包须独占这个 RTC、振荡引脚 PC14/PC15、备份域和 BKP0。常规配置会检查这些资源。实验板没有实测 PCB 版本。

## 接管条件

- 委托的预置程序已启动晶体并设置 RTC 的 24 小时制、实时寄存器旁路和 127/255 两级预分频。32768 ÷ 128 ÷ 256 得到名义 1 Hz。全部校准、移位、闹钟、时间戳、篡改和唤醒功能处于空闲配置。包不启停晶体、不切换 RTC 时钟，也不复位备份域。
- 预置程序先在 BKP0 写 0，设置并核验可信日期，最后写入固定约定值 `0x4E585254`。这个值属于本实验的两个软件参与方，芯片厂商没有定义其含义。仅凭复位日期或 YCM 无法证明已设置，合法年份 00 必须能被读回。BKP1 至 BKP19 和备份 SRAM 保留。
- 读操作要求 TIMER1 正常、RTC_SS 实际推进，然后观察两次连续相同的 SS、TIME、DATE。各 BCD 数字和日期通过现行 IO 合同校验后才发布快照。调用方给出的 `timeout_us` 和 `poll_limit` 均会终止等待。256 Hz 子秒步进约为 3.90625 ms，示例使用 12 ms 和 65536 次轮询。返回原始 YY/月/日/独立星期/时分秒，不给出世纪、时区或走时精度。
- `allow_set` 要求装配显式给定。设定操作先使 BKP0 失效，再取得 INITF，写入日历并退出初始化，观察恢复计数和一致的新值后才提交标记和新的 64 位 generation。若日期仅写入一半，当前 owner 可明确重试或关闭；关断后重新启动将拒绝没有有效标记的日历。复位发生于提交前须由预置程序恢复。
- PMU 时钟如原本打开则保留。预先已打开备份写权限会被视为另一写入者。写保护使用厂商 WPK 序列。关闭时核实 BKPWEN 与自己取得的门控状态。振荡器异常或 INIT 撤回失败时持有可重试的收尾责任，写屏障能关闭即先关闭。读取和写入均由单一特权任务串行执行，外部访问者在该时段保持静默。
- 此模式的闹钟、取消、定期唤醒、校准、深度睡眠和空域初始配置没有行为实现。绕过晶体的外部方波、定期唤醒和其他订货号均在装配期被拒绝。现行 RTC typed dispatcher 对缺失的辅助方法报告 UNSUPPORTED。

## 资料

GD32F470xx Datasheet Rev 2.3 的 LQFP144 引脚图与表 2-4 给出 PC14/OSC32IN 和 PC15/OSC32OUT，对应焊盘 8、9。表 4-15、4-16 第 88 页分别描述晶体和旁路输入。PDF SHA256 为 `ba2041c52ce6660ac2c8203ca258121ecdc2a812dfef3c134fd9895409d4f611`。[官方数据手册](https://www.gd32mcu.com/data/documents/datasheet/GD32F470xx_Datasheet_Rev2.3.pdf)

GD32F4xx User Manual Rev 3.5 第 3.3.1 节第 79 页、3.4.1 节第 87 页起和 4.3.20 节第 137 页起分别定义电池备份、PMU 写保护与时钟门控。第 17.3.2–3、17.3.6–8 节第 334–339 页描述分频、保护、初始化、读取一致性和复位。第 17.4 节第 347–365 页规定寄存器行为。PDF SHA256 为 `79811c2cd9b34fc78f93b198b27f0c2ff5496c6c9405b0038abcdf71d3e3e552`。[官方参考手册](https://www.gd32mcu.com/data/documents/userManual/GD32F4xx_User_Manual_Rev3.5.pdf)

Device limitations of GD32F47x/F42x Rev 1.7 表 1-2 与第 2.2.1 节指出晶体故障后稳定标志可能粘滞，所以上述读写同时检查子秒推进。第 2.6.1 节的平滑校准/FREQI 并用问题与第 2.6.2 节的窗口时效问题均通过拒绝校准状态处理。实验不执行勘误中的振荡器重启程序。未读取实物封装修订码。PDF SHA256 为 `b2aec40604a87cd0b752f688e2491fb65e2abd8370ebdc968b7b97f320385b49`。[官方勘误](https://www.gd32mcu.com/data/documents/errataSheet/Device%20limitations%20of%20GD32F47x.F42x_Rev1.7.pdf)

## 验证与复现

主机合同位于 `tests/behavior/soc/gd32f4xx/rtc/rtc_test.cpp`，通过现行
GoogleTest 注册编译生产 RTC 与原厂 SPL。装配合同位于本目录
`test_package.py`，包含一个正向选择与八个拒绝场景。公开消费者使用同一
生产 CMake 图和生成的 typed factory。原外置原型的 11 项主机测试、9 个
装配场景、故障注入 RED/GREEN 和 ARM 链接属于各自历史输入；迁入路径本身
不继承这些结果。完整集成、SDK 以及精确当前输入须分别执行验证。

在 Nexus checkout 根目录运行装配验证：

```sh
PYTHONDONTWRITEBYTECODE=1 PYTHONPATH=. .venv/bin/python -B \
  tests/integration/assemblies/gd32f4xx_rtc/test_package.py -v
```

在外部输出目录选择已审核的工具链，再通过公开包配置消费者：

```sh
cmake -S tests/integration/assemblies/gd32f4xx_rtc -B /absolute/fresh/rtc-build \
  -DNexus_DIR="$PWD/cmake" \
  -DCMAKE_TOOLCHAIN_FILE="$PWD/cmake/toolchains/arm-gcc.cmake"
cmake --build /absolute/fresh/rtc-build --parallel 1
```

上述命令要求 ARM 编译器可由所选工具链或调用者 PATH 找到，不使用固定工作区路径。

## 板上验证边界

记录实际订货号、封装修订标记、PCB 版本、VBAT 电源与晶体型号。由独立预置程序将已校验日期及 BKP0 约定值写入。实测晶体引脚和 RTC 时间推进，在运行中分别进行复位、主电源掉电带 VBAT 保持、移除 VBAT、设置中断电、短时停振以及恢复后清除写权限。比对日期、BKP0、其余备份寄存器、PMU 门控和日历 generation，使用外部计时基准记录漂移。上述实物步骤尚未执行。
