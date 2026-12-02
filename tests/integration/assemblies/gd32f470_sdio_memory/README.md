# GD32F470ZGT6 有限 SDHC 读写

四个 PIO 装配使用同一个 SDIO 控制器 owner，显式选择只读或可写、1-bit 或
协商 4-bit。`assembly.toml` / `write.toml` 只占 PC8、PC12、PD2；`wide.toml` /
`wide-write.toml` 另占 PC9、PC10、PC11，全部 AF12。它们只描述 LQFP144 精确器件
的软件引脚授权，不代表已知 PCB、卡座或接线。产品负责独立稳定电源、上电等待、
CMD/DAT 上拉、信号完整性和去抖后的物理移除声明。

主机仅选择 `irc16`，IRC48M 线钟标称 200 kHz，CLKPWRSAV=0。准备和 factory 查询
不探测卡；应用显式 activate。范围为 SD v2、SDHC 块寻址和 CSD v2。4-bit 先以
1-bit 读取并确认 SCR 能力，检查 CMD55/ACMD6 接受，再切换主机；不静默降级。
可写装配还要求 CSD 的块写命令类且无永久/临时写保护。只读 ops 没有 write 方法。
MMC、SDSC、8-bit、high-speed、IRQ、DMA、低功耗及 combo card 不在该模式内。
纯 SDIO function 的独立装配仍保持 1-bit，不由这里扩展。

每次读写为 1..32 个连续的 512 字节块，装配可进一步收窄 `max_blocks`；这四份示例
各限两块。单块使用 CMD17/CMD24，多块使用 CMD18/CMD25，随后显式 CMD12 与
R1b/DAT0/CMD13 就绪确认。每块取得独立的新 CRC 标志并 W1C/读回，不把首块的
sticky 标志当作末块成功；数据计数、DTEND、FIFO 清空与总字节数分别确认。若轮询
未及时观察每块标志，保守超时，不猜测丢失的 CRC。勘误 Rev1.7 §2.11.2 的多线
轮询处理只在 DTEND 后忽略 STBITE，其余 CRC、超时和 FIFO 错误始终优先。

## 单扇区 DMA

`dma-rx.toml` 和 `dma-tx.toml` 通过同一个 typed ID 获取状态端口和
`nx_factory_block_async_ref` 有限请求端口。每个装配只启用一个方向，预留
DMA1 通道 3、子外设 4，保持 1-bit 和标称 200 kHz。每次借用一个 512 字节扇区。
缓冲区须 16 字节对齐，完整容量须位于装配导出的主 SRAM，方向权限须匹配。
收发使用 CMD17/CMD24。应用显式激活卡并使用同一任务推进 service。两条向量均
保持禁用，平台不创建后台任务。

驱动在写入 DMA 地址和发送卡命令前读回扇区长度、方向和使能状态。发送
卡命令后再核对 DMA 通道所有权，避免启用被更改的通道。

成功要求 DMA FTF、SDIO 的 DTEND、DTBLKEND、零剩余字节和空闲数据路径全部达成。
撤回 DMA 请求、读回通道关闭后才清除地址。最后确认卡 CMD13 与 DAT0 就绪并发布
SETTLED。取消、CRC 故障或移除需先完成撤回。卡可能已经收到写数据，失败仍只发布
零个确认块。撤回无法确认时调用方继续持有请求和缓冲区，重新调用 service。

## PIO 行为边界

公共调用同步借用缓冲区，返回后无引用。CPU 以完整 32-bit FIFO 访问拷贝数据，TX
每个短临界区最多八个字，不屏蔽整个扇区。完整声明容量须合法、位于获准 CPU SRAM，
并与 owner/config/MMIO 不重叠。成功前不发布确认前缀；任何失败返回零个确认块，
写入可能已经改变介质，不能据此自动重试或推断持久化。失败会保留控制器、卡协议、
宽度转换和 STOP 的阶段收据；显式 sync/stop 恢复不会重放数据。观察到已取得寄存器
域的门控/复位丢失永久保守隔离，恢复寄存器外观不能证明原事务历史。

`main.c` 仅检查准备后尚未探测的公共端口并关闭平台，避免向未知实体卡自动写入。
GoogleTest 使用真实 owner 和原厂 SPL，模型只替换外部 MMIO/卡行为。ARM ELF 仅证明
正常生产图的编译、链接、资源、启动和接口保留；物理执行为 `not_executed`，不能
代替卡互操作、断电、写入耐久、吞吐、模拟边沿或产品发布资格。

依据：GD32F470xx Datasheet Rev2.3 pp35–36、55–56；GD32F4xx User Manual Rev3.5
§24.6.3/4/7、§24.8；F47x/F42x Errata Rev1.7 §2.11.1/2。匹配供应库的原厂
V3.3.3 `Examples/SDIO/Read_write/sdcard.c` 用于核对 SCR FIFO 字节序和能力位；
供应库锁和许可证不变。按直接寄存器表24-32解释长响应分段，未以通用章节的相反
叙述改写现有 CSD 映射。

```sh
PYTHONDONTWRITEBYTECODE=1 PYTHONPATH=. .venv/bin/python -B \
  tests/integration/assemblies/gd32f470_sdio_memory/test_package.py -v
cmake -S tests/integration/assemblies/gd32f470_sdio_memory -B /absolute/fresh/sdhc \
  -DNexus_DIR="$PWD/cmake" \
  -DCMAKE_TOOLCHAIN_FILE="$PWD/cmake/toolchains/arm-gcc.cmake" \
  -DNEXUS_ASSEMBLY_FILE="$PWD/tests/integration/assemblies/gd32f470_sdio_memory/wide-write.toml"
cmake --build /absolute/fresh/sdhc --parallel 1
```
