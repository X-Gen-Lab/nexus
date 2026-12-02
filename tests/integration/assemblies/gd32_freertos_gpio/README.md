# 两块 GD32 板的静态 GPIO 任务

同一公开消费工程调用 `nx_platform_start` 和 `nx_os_run`。应用在启动回调中用
预分配的任务对象及 1024 字节栈创建 LED 任务，成功启动的任务按 250 ms 间隔
写 GPIO。两份参考装配选择 FreeRTOS minimal、GCC ARM_CM4F、SysTick 1 kHz，
保留 2 KiB 主栈，libc 堆和 FreeRTOS 动态分配皆为零。
固件观察结果由 `led_result` 保存。软件装配与 ELF 检查可在未接板时运行。

在仓库根目录且 Arm GNU 工具链已加入 PATH 时，运行下列命令构建 F470。
将板目录替换为 `gd32f403z_eval` 即可构建 F403。已有裸机 GPIO/LED 装配可
用同一工程构建并交给验证脚本，检验应用与内核符号的实际链接状态。

```sh
cmake -S tests/integration/assemblies/gd32_freertos_gpio -B build/gd32-led -G Ninja \
    -DNexus_DIR="$PWD/cmake" -DCMAKE_TOOLCHAIN_FILE="$PWD/cmake/toolchains/arm-gcc.cmake" \
    -DNEXUS_ASSEMBLY_FILE="$PWD/boards/gd32f470_liangshan/assemblies/freertos-led.toml"
cmake --build build/gd32-led
python tests/integration/assemblies/gd32_freertos_gpio/verify.py build/gd32-led
python -m unittest tests.integration.assemblies.gd32_freertos_gpio.test_selection
```

`verify.py`读取实际异常向量并检查 Thumb 入口与强弱符号，递归检查最高优先级
TIMER1 处理程序及其直接调用的函数，两份具名参考的外部中断号均为 28。
它在 JSON 中输出 ELF 摘要与每个向量值。两块实板的上电启动、调度节拍和
LED 周期均待台架记录。
