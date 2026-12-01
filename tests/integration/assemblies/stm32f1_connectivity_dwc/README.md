# STM32F105/F107 USB OTG FS Device

两个软件参考装配选择裸机 Device、EP0 IN/OUT 和已审核的 25 MHz 晶体时钟。
应用通过 typed factory 获得配置过的 Device 和双向控制端点。适配复用
`soc/stm32/common/dwc_otg_device` 的生产 DWC 机制，以同一套设备、
端点和请求合同解释排队、SETUP、地址生效及关闭。

| 接线 | 接入要求 |
| --- | --- |
| PA9 | 固定 B-device 板的实际 VBUS 感知，GPIO 浮空输入 |
| PA11、PA12 | 分别为 DM、DP，由嵌入式 PHY 取得，不设置数字 AF |
| RCC | 25 MHz 参考、HCLK72、PLL48，OTG FS 取得 AHB gate bit 12 |
| NVIC | 只选择 OTG_FS 全局 IRQ 67 |

装配需要显式确认板端接线。驱动检查 live RCC 和设备态，先确认软断开，
再让共享 DWC 初始化。VBUS 无效时停止在软断开，返回状态错误并由 Platform
收回已取得的资源。有效时启动控制端点。停止先收回端点、IRQ 和 FIFO，再关闭
PHY、AHB gate 和已取得的 GPIO gate。ES022 的 DCFG 读延迟由共享机制处理。

`f105vc-bulk.toml` 和 `f107vc-bulk.toml` 在相同 PIO Device 内增加可选的 EP1
Bulk IN／OUT。`f105vc-interrupt.toml` 和 `f107vc-interrupt.toml` 使用两条 Interrupt
方向，轮询间隔由应用的描述符声明并由主机调度。两种装配都为两条方向各持有一个
包，IN 有独立的 16 字 FIFO，OUT 复用 RX FIFO。应用从强类型 factory 取得两方向，
用当前控制 epoch 显式激活，负责描述符
和配置策略。Native 模型经过真实 Connectivity adapter 与共用 DWC，检查短 OUT
包、两个方向互不提前归还以及 RESET 撤回旧请求。基础 EP0 装配保留两条方向的
静态存储。

`f105vc-ep2.toml` 和 `f107vc-ep2.toml` 在 EP1 Bulk IN／OUT 之外选用 EP2
Interrupt IN。通知端点的 8 字节包使用独立的 16 字 TX FIFO，按真实 IN 完成中断
归还请求。该装配只提供 USB 端点，类协议由上层决定。

`f105vc-iso-in.toml` 和 `f107vc-iso-in.toml` 选择同一固定 B-device PIO 的
EP0 双向和 EP1 等时 IN。参考包长 32 B，EP1 持有独立的 16 字 TX FIFO。
应用通过强类型 factory 取得端点，用当前控制 epoch 激活，再提交一个包。共享
DWC 读取实际帧，从下一帧的奇偶选择发送机会。剩余 deadline 至多一秒。成功
表示控制器报告发送完成且归还借用。错过发送机会或者取消时，必须撤回端点、中断和
FIFO 再结清。USB 描述符、周期供包和断流策略由应用负责。

当前为固定 B-device PIO 软件参考。实板接线、VBUS 门限、枚举及等时带宽
处于 `not_executed`。依据为 RM0008 Rev21 §28.16.4 及 §28.17.6。

[RM0008 Rev21 表 30 和第 28 章](https://www.st.com/resource/en/reference_manual/rm0008-stm32f101xx-stm32f102xx-stm32f103xx-stm32f105xx-and-stm32f107xx-advanced-armbased-32-bit-mcus-stmicroelectronics.pdf) ·
[ES022 Rev11 §§2.13.4–2.13.5](https://www.st.com/resource/en/errata_sheet/es022-stm32f105xx-stm32f107xx-device-errata-stmicroelectronics.pdf)

## F107VC ST CDC ACM 软件参考

`f107vc-cdc-acm.toml` 在五方向装配上选编锁定的 ST Device Core 与 CDC 类。
实例、类状态和 staging 由夹具静态持有。复用官方描述符、类配置、线编码控制和
接收处理。首次 OUT 和 EP2 的 10 字节 SerialState 通知均在 SET_CONFIGURATION
状态包确认后提交。初始通知报告当前没有物理载波或线路故障。

发送完成使用已解析端点的包长，保留整包后的 ZLP 和排空行为。类的 HAL 专用发送
回调由夹具替换，沿用 Nexus ST Device 桥接与 DWC 的原有所有权。夹具提供 USB 内
回显和线编码存储。物理串口、电气测量和主机驱动互操作属于实板验收，状态
`not_executed`。
