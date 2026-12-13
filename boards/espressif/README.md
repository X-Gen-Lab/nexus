# ESP-IDF 托管板级装配

每块板的 `board.json` 引用乐鑫用户手册、原理图和模组数据手册。
下表按排针上的 GPIO 编号列出 `example.toml` 的固定接线。输入为 3.3 V 数字
信号，共地。GPIO 输出初始为低电平，未连接到板载 RGB LED。I2C0 需要外部
上拉，示例地址 0x50。EXTI 输入需有确定的外部偏置。

| 板卡和 PCB | GPIO 输出 | UART1 TX/RX | I2C0 SDA/SCL | SPI2 SCLK/MOSI/MISO/CS | PWM | EXTI |
| --- | --- | --- | --- | --- | --- | --- |
| [ESP32-C3-DevKitM-1-N4X V1](esp32c3/board.json) | 3 | 0/1 | 4/5 | 见下文 | 10 | 6 |
| [ESP32-S3-DevKitC-1-N8 V1.1](esp32s3/board.json) | 4 | 5/6 | 7/8 | 11/12/13/14 | 10 | 9 |
| [ESP32-DevKitC-32E V4](esp32/board.json) | 21 | 22/23 | 25/26 | 18/19/32/33 | 4 | 27 |
| [ESP32-C6-DevKitC-1-N8 V1.2](esp32c6/board.json) | 21 | 22/23 | 10/11 | 18/19/20/6 | 3 | 2 |

- C3 的 [SPI 装配](esp32c3/spi.toml) 使用 6/7/5/4，同时释放 I2C 和 EXTI。
  C3 的 GPIO4 至 7 和 C6 的 GPIO6 不可同时用作外部 JTAG。C3 的 GPIO0/1 和
  ESP32 的 GPIO32/33 与外部 32 kHz 时钟互斥。C6 以 v1.2 原理图为准。
- [S3 PSRAM 装配](esp32s3/psram.toml) 使用同版 PCB 的 N16R8，要求引导时
  初始化八线 PSRAM，排针分配与 N8 一致。模组上的 8 MB 是器件容量，实际
  可用容量由 IDF 运行环境决定。其他参考均未装配 PSRAM。
- 仅使用审核过的数字排针。调试器、扩展板、跳线、供电和实际接线需另行核对。
  应用须独占选定的控制器、GPIO ISR 服务、低速 LEDC 通道 0 和定时器 0。
  GPTimer 由 IDF 动态分配，TWDT 只新增用户。启用 TWDT 时应用负责按时喂狗。

## 配置与所有权

托管配置读入 schema 2 TOML、[SoC 事实](../../soc/espressif/facts)、
板级事实和 IDF 生成的 `config/sdkconfig.json`。TOML 中的 `requires` 检查
实际时基、活动核数与 PSRAM，不能覆盖 Kconfig。IDF Flash 映像窗口可以小于
模组容量。初次运行前输出目录必须不存在。以下命令使用 C3 工程的实际配置。

```sh
python tools/esp_idf/generate.py --target esp32c3 \
    --config boards/espressif/esp32c3/example.toml \
    --sdkconfig build/config/sdkconfig.json --output build/c3-bindings
python -m unittest tools.esp_idf.test_generate
```

`resolved.json` 记录四个输入的摘要、运行参数、绑定与独占声明。GPIO 和 UART1
为必选项，其他外设可删除整个表来禁用。静态端口由 `nx_idf_bindings.h` 提供。
同一固定核任务调用 `nx_idf_attach()`，成功后才可使用端口。停止消费者并排空
请求后调用 `nx_idf_detach()`。启动失败时先逆序回滚，使用 `nx_idf_snapshot()`
查看主错误、清理错误与待释放前缀。清理失败时保留资源并重试 detach 直到
IDLE。编译与生成验证不能确认实际电平或时序，物理 HIL 为 `not_executed`。

## 芯片修订与时钟

以 IDF v6.0 的 `components/esp_hw_support/port/<target>/Kconfig.hw_support`
为准。修订号编码为主版本乘 100 加次版本。装配器逐项核对
`ESP_REV_MIN_FULL`、`ESP_REV_MAX_FULL` 与目标对应的同名字段，例如
`ESP32C3_REV_MIN_FULL`。下界必须来自该目标的 Kconfig 选项，上界固定。
`resolved.json` 的 `runtime.eligible_revisions` 只列出映像窗口与下表修订的
交集。交集为空时拒绝装配。此检查不能读取实物 eFuse 或确认实际批次。
当前 UART FIFO 轮询配置要求 `PM_ENABLE=n`，使用过程中禁止切换时钟或休眠。

| 芯片与审核修订 | IDF 上界 | 数据手册 | 技术参考手册 GPIO Matrix 章节 | 勘误 |
| --- | --- | --- | --- | --- |
| ESP32-C3FH4X v1.1 | 199 | [2.5](https://www.espressif.com/sites/default/files/documentation/esp32-c3_datasheet_en.pdf) | [1.4 第 5 章](https://www.espressif.com/sites/default/files/documentation/esp32-c3_technical_reference_manual_en.pdf) | [CPU-863](https://docs.espressif.com/projects/esp-chip-errata/en/latest/esp32c3/02-errata-summary/index.html) |
| ESP32-S3、ESP32-S3R8 v0.0 至 v0.2 | 99 | [2.2](https://www.espressif.com/sites/default/files/documentation/esp32-s3_datasheet_en.pdf) | [1.8 第 6 章](https://www.espressif.com/sites/default/files/documentation/esp32-s3_technical_reference_manual_en.pdf) | [LCD-239](https://docs.espressif.com/projects/esp-chip-errata/en/latest/esp32s3/02-errata-summary/index.html) |
| ESP32-D0WD-V3 v3.0、v3.1 | 399 | [5.3](https://www.espressif.com/sites/default/files/documentation/esp32_datasheet_en.pdf) | [5.9 第 6 章](https://www.espressif.com/sites/default/files/documentation/esp32_technical_reference_manual_en.pdf) | [GPIO-3.14](https://docs.espressif.com/projects/esp-chip-errata/en/latest/esp32/02-errata-summary/index.html) |
| ESP32-C6 v0.0 至 v0.2 | 99 | [1.6](https://www.espressif.com/sites/default/files/documentation/esp32-c6_datasheet_en.pdf) | [1.2 第 7 章](https://www.espressif.com/sites/default/files/documentation/esp32-c6_technical_reference_manual_en.pdf) | [CPU-863、RES-7080](https://docs.espressif.com/projects/esp-chip-errata/en/latest/esp32c6/02-errata-summary/index.html) |

- C3 和 C6 的 CPU-863 涉及跨不同访问属性区域的未对齐加载后紧跟写入。
  使用自然对齐的控制块，不把字节缓冲区强制转换为未对齐的字指针。
- 经典 ESP32 的 GPIO-3.14 限制同组中断。示例已使用 GPIO27 双沿中断，
  禁止在 GPIO0 至 GPIO31 同组再配置其他中断。
- C6 v0.0 的 RES-7080 可能导致 RTC 看门狗复位原因错误。不能只凭该原因
  判定 TWDT 用户失效或决定恢复策略。
- S3 的 LCD-239 涉及 RGB 分频为 1 时的时序和连续帧错误。未来接入需独立
  验证分频、像素时钟极性与帧边界，不能从 LCD 外设存在推断可用模式。

## 扩展接口边界

下表记录 [ESP-IDF v6.0 SoC](https://github.com/espressif/esp-idf/tree/v6.0/components/soc)
各目标 `include/soc/soc_caps.h` 的能力标志。装配器将其与 IDF 生成配置比对，
结果见 `runtime.soc_capabilities`。这些接口保留为扩展目标，托管装配当前
拒绝 `usb`、`i2s`、`sdmmc`、`lcd`、`camera` 配置表。

| IDF 目标 | USB | I2S | SDMMC 主机 | LCD | LCD_CAM 摄像头 |
| --- | --- | --- | --- | --- | --- |
| esp32c3 | Serial/JTAG | 有 | 无 | 无 | 无 |
| esp32s3 | Serial/JTAG、OTG | 有 | 有 | I80、RGB | 有 |
| esp32 | 无 | 有 | 有 | I2S I80 | 无 |
| esp32c6 | Serial/JTAG | 有 | 无 | 无 | 无 |

Serial/JTAG 是专用功能，不能替代通用 USB OTG。SDMMC 主机标志不涵盖
SPI 接卡或 SDIO 从机。摄像头列仅指专用 LCD_CAM，未评估其他采集方案。
