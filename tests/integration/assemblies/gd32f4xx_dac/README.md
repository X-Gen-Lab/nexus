# GD32F4xx 直接 CPU DAC

本软件装配选择 DAC0 的直接 CPU 写入。公共通道 1/2 分别对应原厂
DAC0_OUT0/OUT1，物理焊盘为 PA4/PA5。Board 可通过 `dac-pa4`、`dac-pa5`
或 `dac-pa4-pa5` 分别授权一个或两个输出；装配只能选择已授权通道。
双通道占用同一个 DAC0 控制器。它与 GPIO、ADC 等对所选焊盘的占用不能并存。
这些路由表达数据手册事实，不证明 PCB 接线、模拟负载或板上运行。

GD32F405、F407、F425、F427、F450、F470 的当前 79 个精确订货号均有相关
PA4/PA5 与两路 DAC；目录内的装配测试逐项核对选择。独立 GD32F403 使用另一套
SDK 与时钟/引脚绑定，不能因名称相近而继承本实现。

## 公共行为

- 只有一个串行特权任务控制该 DAC。配置是不可变静态对象，owner 必须首次清零，
  并与配置一起存活到完整关闭成功。factory 查询不初始化硬件，不创建存储。
- 直接模式支持 `u8`、`u12-right`、`u12-left`。公共输入为 8 位或 12 位有效数字码，
  左对齐移位和 8 位原生扩大由 provider/硬件处理，状态返回同一公共数字单位。
- `write_pair` 仅在两通道均被授权时调用原厂 `dac_concurrent_data_set`，一次
  DACC holding-register 写入同时装载两码。非法码和越权通道在写入前拒绝，
  不会先写一个通道。数字原子装载不构成未知负载下的模拟同时性或精度保证。
- 准备过程记录时钟与所选原始引脚字段，配置模拟模式并装载 idle 码；它不启用输出。
  启动按数据手册的 10 µs 唤醒上界进行数字等待，同时遵守调用者绝对 deadline
  和 4096 次轮询上限。时钟故障不会转成无限等待或伪成功。
- 写入的数字回读最多观察 32 次。stop 的 deadline 覆盖最终 idle 回读；成功后
  所选 idle 码保持至完整关闭。关闭须观察 DAC 禁用和所选引脚字段恢复后才释放
  自己取得的时钟；失败保留显式责任，允许同一 owner 重试。既有 GPIOA 时钟与
  无关引脚字段保留。外部复位、门控或并发寄存器改写不属于获准使用方式。
- 不开放波形、软件/外部触发、DMA、定时输出或隐藏 worker；未知模式不得回退。
  `info`/`state` 的输出不能与 owner、不可变配置或 MMIO 重叠。

## 资料与验证

依据 GD32F4xx User Manual Rev3.5 §15.3.1–5（印刷页 309–310）、§15.3.9
（页 311）及 §15.4.9–11（页 318–319）；六份对应数据手册 §2.6 的逐封装
引脚定义、§3.7 与 DAC characteristics 给出通道、PA4/PA5 和唤醒参数。
DAC0 位于 `0x40007400`。厂商资料及精确散列由包的 `facts/references.json`
和原厂来源锁维护，不修改供应商字节。

主机合同位于 `tests/behavior/soc/gd32f4xx/dac/`，使用真实原厂 DAC/GPIO/RCU
算法与显式外部 MMIO 模型。装配测试含当前全部 79 个器件、单通道授权、双焊盘
占用、资源冲突及未实现模式拒绝。ARM 通过公开 CMake 图生成 ELF/BIN/map 和
资源报告；这些结果只证明实际编译、链接与数字软件边界。

```sh
PYTHONDONTWRITEBYTECODE=1 PYTHONPATH=. .venv/bin/python -B \
  tests/integration/assemblies/gd32f4xx_dac/test_package.py -v
cmake -S tests/integration/assemblies/gd32f4xx_dac -B /absolute/fresh/dac-build \
  -DNexus_DIR="$PWD/cmake" \
  -DCMAKE_TOOLCHAIN_FILE="$PWD/cmake/toolchains/arm-gcc.cmake"
cmake --build /absolute/fresh/dac-build --parallel 1
```

工具链或调用者 PATH 须明确提供 ARM 编译器。物理执行为 `not_executed`：VDDA、
VREF、电气范围、负载、实际唤醒/建立时间、输出电压、精度和故障行为仍须实板核验。
软件模型或 ELF 不能代替这些测量，也不代表量产、完整产品发布或完整外设支持。
