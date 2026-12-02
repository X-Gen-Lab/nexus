# GD32F470ZGT6 SDHC 非破坏性读取

此软件参考仅选择 LQFP144 器件的 PC8/PC12/PD2 AF12，分别为 DAT0、CK、CMD。
它不描述已知 PCB 或卡座。外部工程须落实独立稳定的 3.3 V 卡电源、上电等待、
CMD/DAT 上拉、信号完整性及去抖后的移除证据。没有编造 card-detect GPIO。

`sdio-poll` 选择 SD v2 高容量寻址、CSD v2 和只读 PIO。本装配限单个 512 字节
扇区 CMD17；显式增大 `max_blocks` 可选择最多 32 块的有限 CMD18/CMD12。准备与 factory 查询不发现卡；应用显式 activate，才执行 CMD0、CMD8、
ACMD41、CID、RCA、CSD、选择和 CMD13 就绪检查。SDSC、旧版 SD、MMC、SDIO
功能卡、4/8 位、写入、DMA、IRQ、低功耗与高速协商在此模式全部拒绝。
独立的[有限读写装配](../gd32f470_sdio_memory/README.md)显式选择可写与协商 4-bit，
不借用本只读装配的资格。
只读 ops 没有 write 方法，不以读验证证明介质写入或持久化。

所选 `irc16` 平台由 TIMER1 提供同一单调时间域。此端口独占 `clock:ck48m`，
按记录取得并恢复 IRC48M 与其 mux；当前 TRNG 使用相同静态资源，不能并存。
标称线钟是 48 MHz/(238+2)=200 kHz，不旁路，也不设置 CLKPWRSAV。该值并非
实测时钟或时序合格结论。供电、温度、RC 精度及上拉条件须按数据手册在板验证。
Platform 在控制器准备前统一持有 GPIOC/D bank 时钟，只有所有控制器关闭后才释放。

每个调用使用有限绝对 deadline，并有独立循环上限；停摆时钟不产生无限等待。
RM24 要求 CLKCTL/CMDCTL/DATACTL 两次写入间隔至少三个 SDIOCLK 加两个 PCLK2
周期，所选时钟下使用有界 1 µs 同步。状态错误、DTEND、CRC 合格的 DTBLKEND、
512 字节总数、FIFO 撤回与卡就绪分别确认。失败扇区允许已改变，completed_blocks
仍为零；不把数据计数归零当作 CRC 成功。完整 declared buffer capacity 必须不绕回，
并与状态、不可变配置、MMIO 不重叠；当前 ARM CPU 读目标限主 SRAM 192 KiB。

同步返回后不保留调用者缓冲区引用。协议或 host 不确定性独立保留 owner、引脚和
时钟。sync/stop 可恢复同一卡会话，不隐式换卡或重复发现。外部工程确认移除后调用
media_removed；此声明不由超时推断，随后仍须 stop 撤回 host。完整 close 按阶段
撤回命令/数据发布者，复原本次寄存器与所选引脚字段，再释放自己的时钟。失败保持
责任，允许同一 owner 重试。外部复位、门控、寄存器并发改写均不在获准使用范围。

依据 GD32F470xx Datasheet Rev2.3 pp35–36、Tables2-9/2-10 pp55–56；GD32F4xx
User Manual Rev3.5 Chapter24，尤其 pp659–661、691–692、703–716；F47x/F42x
勘误 Rev1.7 §2.11.1/2。单线且 CLKPWRSAV=0 排除这两项多线/节能模式的触发条件。

```sh
PYTHONDONTWRITEBYTECODE=1 PYTHONPATH=. .venv/bin/python -B \
  tests/integration/assemblies/gd32f470_sdio/test_package.py -v
cmake -S tests/integration/assemblies/gd32f470_sdio -B /absolute/fresh/sd-build \
  -DNexus_DIR="$PWD/cmake" \
  -DCMAKE_TOOLCHAIN_FILE="$PWD/cmake/toolchains/arm-gcc.cmake"
cmake --build /absolute/fresh/sd-build --parallel 1
```

GoogleTest 模型只检验数字软件合同，ARM ELF 只证明实际编译、链接、资源与启动映射。
物理执行为 `not_executed`；卡兼容性、拔卡电气、模拟边沿、真实延迟和电源故障仍未测量。
本范围不构成完整 SD/MMC/SDIO 支持、量产或产品发布资格。

`combined.toml` 同时选择 PC0 上的 ADC0 和 NE2 上的 16 位异步 SRAM。平台统一持有 GPIOC 至 GPIOG 的时钟。消费者通过公共接口查询 ADC 与内存窗口，再读取 SDHC 扇区。板包记录各设备的软件接线假设，具体 PCB、卡座、模拟输入和外部 SRAM 的电气验证仍待完成。
