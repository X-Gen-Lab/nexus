# 智能设备组件 SDK 消费验证

同一份公共 C11 应用分别用于 Native 和 STM32F407ZG。应用只依赖 Nexus
接口，组件的供应商头文件、Handle、配置宏和内部工作区布局不能传播到应用。

应用查询 ATECC608B 和 CANopen 的工作区大小，验证这两个接口与 LSM6DSOX
均能拒绝无效的初始化参数。Native 执行应用。F407 检查完整链接、CPU/枚举 ABI、
实现符号及资源预算。验证不初始化真实器件、签名密钥或 CANopen 节点。
各组件的生产 C 合同测试和实板验收独立执行。

`native.toml` 和 `f407.toml` 明确选择可选依赖；`composition.c` 负责平台启停，
`application.c` 保持公共头边界。通过既有 `verify_consumers.py` 的
`native smart components`、`f407 smart components` 入口执行，SDK 必须包含这些
组件和相应锁定依赖，Native 还需要显式 host support。
