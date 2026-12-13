# ESP32-C3 独立组件构建探针

本目录只验证 [锁定版本](../../../dependencies/esp-idf.lock.json) 的 Windows x64 ESP-IDF 工程能为
ESP32-C3 编译、链接和生成镜像。[官方构建系统][build] 拥有顶层工程、工具链、
sdkconfig、启动、FreeRTOS、链接、引导程序和分区。这个工程不进入 Nexus 的
板卡目录、运行时平台选择或 Source SDK。

测试组件直接编译已有的标量 CRC 源码。应用通过公开的 nx_clock_t 回调读取
[ESP Timer][timer]，将单次时间样本交给 CRC。这个调用只验证编译、ABI 和符号
归属。没有实板执行结果，不授予 HAL、OS 适配、IRQ、DMA、时钟精度、整机或
其他 ESP 型号的支持资格。

## 离线执行

准备[官方版本][release]及其子模块和 Python 环境，按该版本的
[工具清单][tools]保留 Win64 RISC-V 编译器原始 ZIP。用 IDF 环境设置
IDF_PATH、IDF_TOOLS_PATH、IDF_PYTHON_ENV_PATH、ESP_ROM_ELF_DIR 和 PATH，
确保 CMake、Ninja、Git 和 riscv32-esp-elf-gcc 可直接调用。探针不下载依赖。
在仓库根运行下列命令，将环境变量中的 ZIP 路径指向所保留的本地文件。

    python scripts/ci/esp32c3_probe.py --archive "$env:ESP_RISCV_ZIP" --output build/c3-01

每次指定新目录。探针读取生成后的 FreeRTOS tick 频率，附加
--expect-freertos-hz 100 可要求它与调用方预期一致，不会写入内核配置。
不匹配即失败。成功时输出目录下有 probe.json，保留输入与输出摘要、命令回执、
应用和引导程序的符号归属、编译数据库、ELF、map、BIN 和分区证据。
ESP-IDF 的构建目录为 b。失败时保留本次日志，不生成成功报告。

无需安装 IDF 即可单独运行拒绝路径测试。

    python -m unittest discover -s scripts/ci -p test_esp32c3_probe.py

[release]: https://github.com/espressif/esp-idf/releases/tag/v6.0
[tools]: https://github.com/espressif/esp-idf/blob/v6.0/tools/tools.json
[build]: https://docs.espressif.com/projects/esp-idf/en/v6.0/esp32c3/api-guides/build-system.html
[timer]: https://docs.espressif.com/projects/esp-idf/en/v6.0/esp32c3/api-reference/system/esp_timer.html
