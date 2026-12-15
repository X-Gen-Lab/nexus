# 平台维护检查

本目录维护精确依赖来源、选中配置和公共接口版本的检查。
厂商库存及原始许可证保留，未选中的系列不进入默认准备、编译和 SDK。

```sh
python tools/maintenance/capabilities.py --check
python tools/maintenance/compatibility.py
```

`capabilities.py --assembly <assembly.toml>` 调用真实 resolver，输出器件、板卡、
后端、模式、资源 owner 和明确限制。配置通过不代表模型、链接或 HIL 已执行。
`consumer_profiles.py` 是真实 SDK 消费者配置的唯一列表，由消费者验证器复用。
来源检查工具验证 gitlink、源码和许可证，不下载或自动修改来源锁。

`source_catalogue.py` 定义允许的来源，`source_selection.py` 根据装配选择所需来源，
`source_checkout.py` 核对本地检出。准备命令和来源锁共用检出核验。
在已安装的 SDK 中，锁命令从[配置入口](../configure/sdk.py)取得整包验证器。
打包器调用各成员的校验函数，成员不得反向启动整包校验或依赖开发命令。

全局能力与派生文档在 testing 域检查一次，`--check` 留作显式维护入口。
每次能力扫描只在本批夹具内复用内置生产包同一精确料号的只读 SoC 事实和路线。
每份装配均重新发现包、核对输入摘要并独立解析板卡、资源和依赖来源。批内复用时
若包或输入发生变化，扫描失败。单份装配查询、外部包及已安装 SDK 独立解析。
不模拟人员席位，也不生成依赖升级建议台账。依赖变更通过普通 PR，执行相关来源锁、
许可证、编译与 SDK 消费者检查；未选库存不进入普通构建。
