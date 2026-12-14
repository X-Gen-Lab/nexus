# ESP-IDF 资源观测与上板准备

`physical_qualification = not_executed`。程序在固定 CPU 的 IDF 主任务内执行一轮
`nx_idf_attach` 与 `nx_idf_detach`，观测资源变化。若释放失败，原任务每秒重试并记录结果。
回放只能验证解码和文件关联。此工具不签发硬件资格，也不生成
[站点准入工具](../../../tools/hil/README.md)的验收记录。

## 软件配置

以 [C3 装配](../../../boards/espressif/esp32c3/example.toml) 和
[板卡事实](../../../boards/espressif/esp32c3/board.json) 为准。
ESP32-C3-DevKitM-1-N4X，PCB V1，MINI-1-N4X，ESP32-C3FH4X，
40 MHz 晶振，3.3 V I/O，4 MiB Flash，未启用 PSRAM。开发构建使用 IDF 6.0
默认的 2 MiB Flash 配置，单核 160 MHz，Tick 100 Hz，主任务栈 3584 B。
物理试验前须核对模组标记、实际芯片修订、勘误、启动引脚和分区，按实物重新确认配置与镜像。

以下命令在仓库根目录运行。先启用锁定的 IDF 环境并关闭组件联网。
将 `SDK` 指向独立的 Source SDK 内 `share/nexus/src`，`OUT` 指向空的绝对路径。
开发样本使用 `NEXUS_ALLOW_SOURCE_SDK_FIXTURE`，正式 SDK 去掉此选项。
交叉编译时也可将本目录的 CMakeLists.txt 和 main 复制到仓库外作为源目录。

```sh
export IDF_COMPONENT_MANAGER=0
cmake -S tests/integration/esp_hil -B "$OUT" -G Ninja \
  -DIDF_TARGET=esp32c3 -DSDKCONFIG="$OUT/sdkconfig" \
  -DNEXUS_ROOT="$SDK" -DNEXUS_ALLOW_SOURCE_SDK_FIXTURE=ON \
  -DNEXUS_ASSEMBLY="$SDK/boards/espressif/esp32c3/example.toml"
cmake --build "$OUT" -j2
python -B -m unittest discover -s tests/integration/esp_hil -v
python -B tests/integration/esp_hil/esp_capture.py --build "$OUT" \
  --replay "$RAW" --output "$NEW_DIR"
```

## 站点操作示例（未执行）

仅在专用测试板上，经站点授权并核实供电、接线、串口、镜像及备份后执行。
烧录会写入 Flash。先断开业务负载，GPIO3 与 GPIO10 留空或接高阻探头。
控制台使用 UART0，TX21、RX20，115200 8N1。串口打开可能改变复位线。
采集器只读 30 秒，打开后手动复位一次。重复启动需新建一次采集。
若板卡或固件身份不符、异常发热或电流超限，立即停止试验并隔离设备。

```sh
idf.py -C tests/integration/esp_hil -B "$OUT" -p "$PORT" flash
python -B tests/integration/esp_hil/esp_capture.py --build "$OUT" \
  --execute-serial "$PORT" --output "$NEW_DIR"
```

## 原始证据与协议

使用新目录，父目录须已存在。先保存 `serial.bin`，再写 `observations.json`。
超过 1 MiB 时保存至第一个超限字节后报错。仅在本地受控环境保存原始日志，
禁止记录凭据。另存板卡序号、芯片修订、接线图、仪表校准信息、环境和测试时间。
同时归档完整构建目录、SDK 身份和启动日志。工具校验未签名应用 BIN 的附加摘要、
描述符内 ELF 摘要以及装配中的 SDK 配置摘要，报告保留各文件 SHA-256。
这些检查不认证设备来源。回放标记为 `not_executed`，现场采集仅为 `executed_unqualified`。

每条记录用 ASCII 空格分隔，以 LF 或 CRLF 结束。启动日志可混入行间。

```text
NXH1 elf_sha256 target phase us free largest dma_largest stack_unused cores core status
```

阶段依次为 READY、ATTACH、DETACH。仅释放失败后允许 RETRY。
时间为单调微秒。后三个内存池读数分别为内部可逐字节访问堆的可用字节、
最大连续块、内部 DMA 最大连续块。它们独立采样，能力可重叠，不能相加或据此推断峰值。
`stack_unused` 为主任务截至采样时的最小未用字节，串口打印自身也消耗栈。
最后三项为活动核数、当前核号和无符号 Nexus 结果码。任一操作失败均保留记录并返回非零退出码。
缺行、乱序、时间倒退、核迁移或身份不符也会失败。

## 后续实测计划（均未执行）

固件只执行上述资源观测。以下场景需单独的试验固件和外部仪表，各次换装必须重新构建、
记录哈希并重新核对引脚。由站点预先固定负载、重复次数与验收阈值。

| 场景 | 操作与观察 |
| --- | --- |
| GPIO、PWM 与 IRQ | 逻辑分析仪观察 GPIO3 翻转和 GPIO10 占空比。向 GPIO6 输入双沿，另取已获准的标记引脚观测回调，保存边沿至标记延迟分布、漏报和注销后事件。 |
| UART、I2C | UART1 TX0 接 RX1，115200 回环序号帧，比较字节并验证断线超时。GPIO4/5 外接合规上拉及 0x50 测试从机，记录组合读的重复起始、NACK 和总线恢复。 |
| SPI、DMA、Cache | 改用 [SPI 装配](../../../boards/espressif/esp32c3/spi.toml)，拆除 I2C 和 GPIO6 激励。SPI2 时钟 6，MOSI 7，MISO 5，CS 4。对比回环、守卫字节和超时排空。S3 N16R8 另核 PSRAM 限制及 Flash 忙窗口，拒绝未证明安全的 Cache 关闭路径。 |
| SMP 与栈 | S3 DevKitC-1 V1.1 N8 双核分别固定生产者与消费者，交错通知、队列关闭、退出和回收。检查序号、代次、停机后引用及每任务栈水位。 |
| Wi-Fi、BLE | 在隔离站点用[连接消费者](../esp_connect/README.md)测试 TCP 背压、UDP 边界、GATT 订阅、断连和重连，核对缓冲区结清和回调退出。凭据归站点。 |
| Flash、功耗 | 仅允许专用空白测试分区，核对边界后写读校验并检查相邻区未变。校准电源分析仪，同步记录空闲、负载、休眠、唤醒电流和时间域变化。 |
| 故障注入 | 逐项制造资源占用、分配不足、部分初始化失败、撤销失败、迟到事件。核对首错、清理错误、保留责任及重试结果。排空前不得复用借用缓冲区。 |
