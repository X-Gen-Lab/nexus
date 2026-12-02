# GD32F470ZGT6 MMC 4.2 单扇区软件参考

选择 `protocol = "mmc"` 和 `mode = "sdio-mmc-poll"`。固定 PD2 CMD、
PC12 CLK、PC8 DAT0，均为 AF12。独立软件板包只描述资源授权。产品保证
VCC/VCCQ 与板端 3.3 V 电平匹配、稳定供电以及设备所需的外部上拉和上电时序。
IRC16 系统与 IRC48M SDIO 时钟输出标称 200 kHz，1-bit SDR，保持时钟省电关闭。

Platform 启动和 factory 查询均不给介质发命令。调用者显式激活。
CMD1 使用 R3，等待就绪后校验扇区寻址和选择的 OCR 窗口。CMD3 使用主机分配的
RCA 和 R1。CMD8 读取完整的 512 字节 EXT_CSD。几何发布要求 CSD v1.2，
或者 CSD 结构 3 委派给 `EXT_CSD[194]` 且声明 v1.2。CRC、控制器排空和
CMD13/DAT0 就绪均须确认。EXT_CSD 修订 2 的 `SEC_COUNT[215:212]` 使用小端
编码，必须大于 4,194,304 个扇区。2 GiB 及以下容量属于 MMC 4.2 字节寻址范围。
访问只接受一个 512 字节用户区扇区，以 LBA 作为 CMD17 参数。

写入、缓存刷新、分区切换和机械热拔接口均超出软件参考范围。正常单块读
以卡回到 TRAN 并就绪结束。失败保留待排空的 owner。恢复仅在 CMD13 确认
卡仍处于数据状态时发 CMD12。关闭再确认 DAT0/卡状态、撤回主机以及还原资源。
诊断超时不能代替移除或断电历史。

依据为 GD32F470xx Datasheet Rev2.3 pp35–36、55–56、72、104，
GD32F4xx User Manual Rev3.5 §§24.2、24.4.1、24.5.1、24.6.4，
F47x/F42x Errata Rev1.7 §2.11，JEDEC JESD84-A43 §7.3.3、表 35、64 和 65，
以及 JEDEC JESD84-B51 §§6.4.2、7.4.52。主机模型使用合成容量检验
寻址边界和字节序。本参考的介质实物、布线、互操作和 HIL
状态为 `not_executed`。eMMC 后续修订的电气、初始化和分区约束应独立验证。
