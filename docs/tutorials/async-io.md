---
id: tutorials.async-io
type: tutorial
audience: consumer
source_language: zh_CN
---

# 沿一次 UART 请求理解借用

完成 [Native 应用](first-native.md)后，在同一终端换一组边界值。15 应被接受，16 应被拒绝。确认仍能看到四行成功输出。

```sh
"$PRODUCT_DIR/build/bin/power" 15 16
```

## 追踪回复存储

在 [node.c](../../tests/integration/robot/node.c) 中，`robot_receive` 以 20,000 微秒的有限预算计算绝对期限。`nx_uart_port_submit` 接受后，`pending` 阻止下一条命令覆盖回复。`robot_service` 推进端口，使用 `nx_request_result` 确认结清并取得最终状态与字节数。

## 检查排空失败

在 [scenario.c](../../tests/integration/robot/scenario.c) 中找到 `NX_REQUEST_QUARANTINED`。模型阻止排空并推进时钟。期限已到，但读取结果仍返回 `NX_ERROR_BUSY`，回复字节保持不变。解除故障后才能取得 `NX_ERROR_TIMEOUT` 并恢复接收。

最后一次故障期间，`robot_stop` 关闭准入并请求取消。`robot_join` 仍返回 `NX_ERROR_BUSY`。继续推进至结清后再停止平台。其他实现须核对各自的[完成条件和所有权](../explanation/ownership.md)，模型的推进步数不能推断真实线路时序。
