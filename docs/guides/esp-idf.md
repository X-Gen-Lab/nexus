---
id: guides.esp-idf
type: how-to
audience: consumer
source_language: zh_CN
---

# 在 ESP-IDF 中构建 Nexus

使用[精确软件参考](../reference/platforms/support.md)生成应用、引导程序、分区表和检查报告。以下命令是未逐条执行的使用示例，工作目录为完整仓库根，宿主为 Linux x86_64、Bash 和 Python 3.12。不要在产品分区或连接执行器的硬件上直接运行参考工程。

## 准备一次

在新目录按[依赖锁](../../dependencies/esp-idf.lock.json)准备 IDF、递归子模块和编译器。先核对来源再运行安装程序。首次准备需要网络。保留下载的工具归档供后续离线检查。

```sh
set -e
work="$(mktemp -d)"
export IDF_TOOLS_PATH="$work/tools"
python3.12 -m venv "$work/host"
export PATH="$work/host/bin:$PATH"
python -m pip install -r dependencies/environment-tools.txt
git clone --depth 1 --branch v6.0 https://github.com/espressif/esp-idf.git "$work/idf"
test "$(git -C "$work/idf" rev-parse HEAD)" = "$(python -c 'import json; print(json.load(open("dependencies/esp-idf.lock.json"))["commit"])')"
git -C "$work/idf" submodule update --init --recursive --depth 1
"$work/idf/install.sh" esp32,esp32s3,esp32c3,esp32c6
source "$work/idf/export.sh"
python -m pip install -r dependencies/esp-idf-linux-cp312.txt
python -m pip check
python -B tools/esp_idf/identity.py --sdk "$IDF_PATH" --archives \
  --compiler "$(command -v riscv32-esp-elf-gcc)"
```

身份检查失败时，核对归档、子模块、编译器和 Python 环境，重新准备受影响的输入。不得修改第三方源码绕过检查。

## 编译并核对镜像

在同一终端设置 `root="$PWD"`，从检出源码构建。切换目标或装配时使用新目录。下面以 C3 为例，其他目标名为 `esp32s3`、`esp32` 和 `esp32c6`。

```sh
export IDF_COMPONENT_MANAGER=0
root="$PWD"
target=esp32c3
out="$work/build-$target"
assembly="$root/boards/espressif/$target/example.toml"
cmake -S tests/integration/esp_idf -B "$out" -G Ninja \
  -DIDF_TARGET="$target" -DSDKCONFIG="$out/sdkconfig" \
  -DNEXUS_ROOT="$root" -DNEXUS_ASSEMBLY="$assembly"
cmake --build "$out" --parallel 2
python -B scripts/ci/esp_hosted.py --build "$out" --target "$target" \
  --root "$root" --assembly "$assembly" --output "$out/report.json"
```

检查 `esp-idf/nexus/bindings/resolved.json` 的输入摘要和资源计划，再核对 `report.json` 中的 ELF、BIN、map、编译器、内核与启动符号。检查脚本针对参考工程的单应用分区。开发树上的报告仅供调试。镜像体积和静态段大小不能证明运行期堆峰值、栈余量或中断延迟。

C3 选择 SPI 时改用 `spi.toml`。S3 的 N16R8 使用 `psram.toml`，配置时另传 `-DSDKCONFIG_DEFAULTS="$PWD/tests/integration/esp_idf/psram.defaults"`。生成器读取 IDF 的实际 `config/sdkconfig.json`，要求与 TOML、SoC 和 Board 一致。拒绝后先修正输入再重新配置，不得沿用旧生成物。新板先核对模组、原理图、勘误和保留引脚，再补充事实、绑定和冲突测试。

## 让外部工程消费源码包

在干净检出中制作并校验独立包。按[源码包指南](use-source-sdk.md)移动整个前缀。应用目录来自完整仓库的测试工装，包内只提供选中的平台源码，IDF 单独准备。

```sh
prefix="$work/sdk"
python -B cmake/package/package_source_sdk.py --source "$PWD" \
  --output "$prefix" --backend idf_freertos
root="$prefix/share/nexus/src"
python -B "$root/cmake/package/package_source_sdk.py" --verify "$root"
cp -R tests/integration/esp_idf "$work/app"
cmake -S "$work/app" -B "$work/external" -G Ninja -DIDF_TARGET=esp32c3 \
  -DSDKCONFIG="$work/external/sdkconfig" -DNEXUS_ROOT="$root" \
  -DNEXUS_ASSEMBLY="$root/boards/espressif/esp32c3/example.toml"
cmake --build "$work/external" --parallel 2
```

开发快照需要打包参数 `--development-fixture` 和显式消费参数 `-DNEXUS_ALLOW_SOURCE_SDK_FIXTURE=ON`。该组合不授予发行资格。产品可参考[工程入口](../../tests/integration/esp_idf/CMakeLists.txt)，在 IDF 发现组件前把 `integrations/esp_idf/nexus` 加入 `EXTRA_COMPONENT_DIRS`，由应用组件声明 `REQUIRES nexus`。

解析结果中的 `bindings[].kind` 决定常规外设的编译范围。GPIO 和 UART 必选，C3 的 I²C 与 SPI 互斥，经典 ESP32 不提供该 I²C 端口。直接使用扩展时，在应用顶层 CMake 引入 `project.cmake` 后、调用 `project()` 前声明所需列表。例如，`idf_build_set_property(NEXUS_IDF_EXTENSIONS "adc;socket")` 只选用 ADC 和套接字扩展。其余选项为 `counter`、`partition`、`twai` 和 `wave`，实际可用性仍受芯片和 SDK 限制。

## 运行与退出

1. IDF 启动 FreeRTOS 后，在同一固定核任务中调用 `nx_idf_attach()`。成功后才使用生成的只读端口。应用负责推进 I/O 和监督任务。参考[静态任务和退出](../../os/esp_idf/README.md)。
2. 以 `esp_timer_get_time()` 提供的本次启动单调时间计算绝对期限。保持时钟稳定，活动期间禁止切换睡眠或动态调频。深睡重启后重建时间域。不得继续消费旧期限。
3. 关闭准入并排空请求、回调和观察者，再调用 `nx_idf_detach()`。用 `nx_idf_snapshot()` 分别检查主错误和清理错误。撤回失败时保留原计划和存储，重试至空闲。见[托管合同](../../platform/hosted/README.md)。

[内存借用](../../core/include/nexus/core/memory_region.h)要求外部串行化。一次只借出一个完整对象，排空失败时保留原代次。片内 DRAM 用于控制状态、原子字和任务栈。S3 外部 RAM 仅用于显式准入的缓存依赖数据，不能作为 DMA 或关闭缓存时的存储。IRAM 地址检查不证明调用链、常量和间接访问在关闭缓存时安全。

[可选 C3 连接工程](../../tests/integration/esp_connect/README.md)默认不联网。应用拥有凭据、套接字和主机任务。Wi-Fi 断线或地址变化使旧会话失效。TCP 和 UDP 使用即时调用，返回后结束缓冲借用。NimBLE GATT 明文实验仅限隔离环境，通知成功只表示入队。失败时保留尚未撤回的处理器，停止并会合任务后再释放协议栈。

## 后续实板验证计划

物理 HIL 为 `not_executed`。先记录板号、芯片修订、模组、固件摘要、探针与负载。核对[布线](../../boards/espressif/README.md)、供电和分区，备份实验板后才可在同一终端运行未执行示例 `idf.py -C tests/integration/esp_idf -B "$out" -p "$PORT" flash monitor`，其中 `PORT` 指向确认过的串口。烧录会改写闪存。

参考镜像只覆盖软件消费。按[测量流程](performance-hil.md)另备测量程序，用串口逐行记录用例、启动代次、核心、单调时间、结果和原始错误。保留串口原文和同步仪器波形。分别测试 GPIO 回环、UART 超时、I2C NACK、SPI 排空、跨核关闭、DMA 撤回与缓存、网络断连及 BLE 背压。只在专用测试分区执行写擦。独立测量栈高水位、中断延迟和功耗。
