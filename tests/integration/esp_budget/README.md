# ESP-IDF 6.0 链接资源预算

用同一目标、工具链与配置观察独立消费者。每个配置只保留实际引用的
符号。默认装配使用 [Hosted 测试工程](../esp_idf/CMakeLists.txt)，无线负载使用
[连接工程](../esp_connect/README.md)。这里的配置只用于软件测量。物理资格为
`not_executed`。

## 建立预算时的测量

下表为 Linux x86-64、ESP-IDF 6.0 首次测量的开发树基线，单位为字节。
对应 `initial-report.json` 的 SHA-256 为
`8f902e8f147f5bf38089c654334ce2d753a57cfbbe2d749a235a38efe0135f4a`。
每次复验须重新读取实际产物。Flash 按未签名应用 BIN 长度计，不包括
Bootloader、分区表或应用分区空余空间。静态内部 RAM 为 DATA、BSS 和
NOINIT 之和。IRAM 包括向量与对齐段。JSON 按原样保留 RTC 和地址占位段。
占位别名、单个符号大小与栈声明不应重复累加。

| 默认目标 | 核数 | 最小 BIN | 完整 BIN | Δ BIN | IRAM | DATA | BSS | ROData |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| ESP32-C3 | 1 | 119920 | 299248 | 179328 | 47104 | 6632 | 10312 | 53804 |
| ESP32-S3 | 2 | 144112 | 341488 | 197376 | 65792 | 13088 | 9088 | 66912 |
| ESP32 | 2 | 120800 | 300992 | 180192 | 59048 | 11428 | 9096 | 61620 |
| ESP32-C6 | 1 | 125472 | 342560 | 217088 | 52928 | 7240 | 10752 | 63372 |

表中差额包含组件选择引发的 SDK 配置变化。C3、S3、C6 的
`GDMA_CTRL_FUNC_IN_IRAM` 从关闭变为启用。C3 Wi-Fi 和 NimBLE 联合消费者的
BIN 为 1029520 B，IRAM 84480 B，内部静态 RAM 36968 B，使用独立的
4 MB Flash 与大应用分区配置。此结果不能分摊成单个网络 API 的开销。

完整工程在 BSS 中声明 4096 B 的对端任务栈，IDF 主任务栈为 3584 B。
对端控制块在 RISC-V 上为 196 B，在 Xtensa 上为 200 B。每个实例的实际
链接大小见 JSON 的 `instances`。默认负载采用 UART FIFO、适用时使用非
DMA SPI，另做一次 ADC 单次采样，不声明应用自有 DMA 缓冲。
按需启用的连续 ADC 请求 1024 B 存储与 64 B 转换帧。RMT DMA 模式请求
256 个符号。SDK 内部分配与描述符还需单独核算。堆峰值、栈高水位、碎片、
实际时延和功耗均未测量。

## C3 独立消费者的净增量

开发包 `.nexus-source-sdk.json` 摘要为
`b6263d5fb7ad0887df765cbeb2358966ee2253057a47dfb4f257ac2ba8538b0e`。
下表每行都与同配置的空应用比较，包括测试调用本身的成本。纯算法对照为
`baseline`，其余对照为已选择组件但无 Nexus 符号保留的 `hosted_idle`。
各负载独立链接，增量不能相加。

| 负载 | BIN 增量 | IRAM 增量 | 内部静态 RAM 增量 |
| --- | ---: | ---: | ---: |
| scalar · CRC | 544 | 0 | 8 |
| os · 单调时间与通知 | 464 | 0 | 104 |
| gpio · GPIO3 输入 | 4624 | 0 | 64 |
| assembly · 完整资源接入、撤回与快照 | 55520 | 2560 | 732 |
| socket · 非阻塞流 | 75696 | 0 | 1440 |

## 重建与核验

以下命令是独立路径示例。使用已激活的锁定 IDF 环境，关闭联网组件管理，
将 `sdk` 指向已校验的独立包内 `share/nexus/src`，将 `work` 设置为全新的外部绝对
路径。从仓库根目录复制测试工程。非发布开发包须显式追加
`-DNEXUS_ALLOW_SOURCE_SDK_FIXTURE=ON`。每次生成后立即保留对应配置和产物。

```sh
set -eu
export IDF_COMPONENT_MANAGER=0
mkdir -p "$work"
cp -R tests/integration/esp_budget "$work/app"
for p in baseline scalar hosted_idle os gpio assembly socket; do
    out="$work/build"
    cmake -S "$work/app" -B "$out" -G Ninja -DNX_PROFILE="$p" \
        -DIDF_TARGET=esp32c3 -DSDKCONFIG="$out/sdkconfig" \
        -DNEXUS_ROOT="$sdk" -DNEXUS_ASSEMBLY="$sdk/boards/espressif/esp32c3/example.toml"
    cmake --build "$out" --parallel 2
    mkdir -p "$work/$p/config"
    cp "$out"/nexus_budget.* "$out/project_description.json" "$work/$p/"
    cp "$out/config/sdkconfig.json" "$work/$p/config/"
done
python -B scripts/ci/esp_budget.py \
    --image base baseline "$work/baseline/nexus_budget.elf" \
    --image crc scalar "$work/scalar/nexus_budget.elf" \
    --image idle hosted_idle "$work/hosted_idle/nexus_budget.elf" \
    --image app assembly "$work/assembly/nexus_budget.elf" \
    --compare base crc --compare idle app --selection base app \
    --output "$work/report.json"
```

`--compare` 拒绝芯片、编译器摘要、IDF 修订或 sdkconfig 摘要不同的输入。
`--selection` 允许变更配置，并列出新增、删除和修改的键。GPIO 测试限定在
C3 示例板的 GPIO3 排针。socket 测试使用无效描述符，不发送外部数据。

## 六种 Hosted 装配的工程门禁

每种装配有一份 JSON。默认装配使用目标名，其他装配追加变体名。预算与完整
工作负载、编译器、IDF 版本、核数和配置摘要绑定。C3 默认装配与 SPI 的
sdkconfig 摘要相同，所用控制器与引脚不同，必须按实际装配核对。
Flash 上限取下一 4 KiB 扇区边界，IRAM 取下一 1 KiB，静态 DRAM 取下一
256 B。超限时检查链接图和新增保留符号，重新评审预算。

两个变体沿用上述规则。基线为 `3ed85a177` 的 Linux x86-64、锁定 IDF v6.0、
Hosted 完整工程，下表各项为实测值和上限，单位为字节。

| 装配 | 应用 BIN | IRAM | 内部静态 RAM | 外部静态 RAM |
| --- | ---: | ---: | ---: | ---: |
| [C3 SPI](esp32c3-spi.json) | 304016 / 307200 | 55296 / 56320 | 17204 / 17408 | 0 / 0 |
| [S3 PSRAM](esp32s3-psram.json) | 349168 / 352256 | 69376 / 69632 | 23116 / 23296 | 0 / 0 |

S3 N16R8 使用 [PSRAM 启动配置](../esp_idf/psram.defaults)。六个工程都没有
向外部 RAM 放置静态数据。计量包括 `.ext_ram.bss` 和 `.ext_ram_noinit`，
排除 `.ext_ram.dummy` 占位段。工程上限减实测值只表示工程预算余量。
芯片空闲内存、外部 RAM 可用空间和运行期分配需要另行测量。

按[构建指南](../../../docs/guides/esp-idf.md)在仓库根完成对应装配的构建。
在同一终端执行下列命令。每次从本次实际镜像量取资源，生成 `memory.json`，
在 `report.json` 记录其摘要。CI 按装配、配置、编译器和原始产物核对两份回执，
从应用 BIN 和 ELF 节尺寸重算预算。单独的测量报告不能建立该资格。

```sh
python -B scripts/ci/esp_hosted.py --budget --build "$out" --target "$target" \
    --root "$PWD" --assembly "$assembly" --output "$out/report.json"
```
