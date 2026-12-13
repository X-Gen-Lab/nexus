# ESP32-C3 可选连接验证

本工程针对 [C3 参考装配](../../../boards/espressif/esp32c3/example.toml)
和[锁定的 ESP-IDF](../../../dependencies/esp-idf.lock.json)。把本目录复制到外部工程，
激活已准备的 IDF 环境，设置 NEXUS_ROOT 为已校验的 SDK 中 share/nexus/src 的绝对路径。
以下命令只生成软件镜像。开发快照额外传入
`-DNEXUS_ALLOW_SOURCE_SDK_FIXTURE=ON`。物理资格为 `not_executed`。

```sh
export IDF_COMPONENT_MANAGER=0
cmake -S . -B out -GNinja -DIDF_TARGET=esp32c3 -DSDKCONFIG="$PWD/out/sdkconfig" \
  -DNEXUS_ROOT="$NEXUS_ROOT" \
  -DNEXUS_ASSEMBLY="$NEXUS_ROOT/boards/espressif/esp32c3/example.toml"
cmake --build out
```

应用仅在隔离实验网络中使用。默认不联网。产品预先配置自己的 Wi-Fi 站点和 NVS，
本工程只读取 `nx_demo` 命名空间。不得将凭据、NVS 分区或私有地址提交到仓库。

| 输入 | 运行约定 |
|---|---|
| `peer` 字符串和 `port` 非零 u16 | 对 IPv4 回显服务依次发送一个 UDP 和 TCP 字节 0xA5。串口结果码 0 表示收到预期值。|
| `ble` 为 u8 值 1 | 启动一次 60 秒的明文 NimBLE 实验。服务 UUID 为 `590523d2-6c1a-4b22-898a-1c6cb28a9d00`。订阅尾号 01 的特征后写入 1 至 20 字节，观察通知。|

应用任务持有套接字并串行操作。默认事件循环只发布网络代次。断线、失去地址或
新地址会使旧代次失效。进行中的即时系统调用仍可完成。操作返回后不再借用缓存。
处理器撤回失败时适配器不再接收请求，保留注册收据供重试。IDF 的事件注册会分配内存。
GATT 由应用显式提供固定栈任务。主机回调串行处理连接、订阅、写入和退出。
通知复制到 NimBLE 缓冲池，资源不足返回背压，成功只证明入队。
主机停止、任务 join 成功后才释放协议栈。SDK 停止可能无限等待。实验程序遇到
不可恢复的初始化或退出故障会停止运行。产品负责认证、加密、重试和恢复。
