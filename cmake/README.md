# 构建目标与静态固件组合

CMake 维护唯一源码和链接依赖图。包发现验证 SDK 并提供 API，应用显式调用
`nexus_add_platform(ASSEMBLY ...)` 选择 TOML；生成结果只提供选择、静态连接、布局
与输入身份。根工程的 `NEXUS_ASSEMBLY_FILE` 仅用于维护 preset，不是外部应用的隐式入口。

自有 CMake 使用锁定的 gersemi，四空格、80 列，章节横线保持 77 字符。
短文件优先用空行，不为缩短根文件增加转发层。格式检查不修改或暂存文件：

```sh
python scripts/tools/cmake_format.py --check
python scripts/tools/cmake_format.py
```

第二条命令显式格式化自有文件；vendor、依赖和构建输出不参与。普通提交使用同一检查。

自主管理装配按[精确支持范围](../docs/reference/platforms/support.md)选取生产包。器件宏与
startup 从型号事实导出；官方 HAL／LL、Device 和 Handle 保持私有。未选模块不参与
编译，section GC 再移除未引用函数，两者分别验证。

[STM32Official.cmake](../soc/stm32/stm32f4/sdk/STM32Official.cmake) 在同一次 configure 首次使用官方源码时完整验收选中 HAL／
CMSIS 与 SDK 输入，并保存由 SHA256 绑定的唯一 pending 快照；全部根目录延迟操作
完成后再完整复核内容、文件系统与 Git 身份。同字节重写也会失败。每个 target 的
类型、器件、ABI、私有 include 和源码选择仍分别检查，不共享对象配置。
快照只在本次 configure 内有效，不缓存测试或资格结果；下一次 configure 重新验收。
输入依赖从同一快照投影，Git 的缺失候选使用精确文件 probe，不依赖锁目录时间戳。

外部工程自身提供 `main.c` 与 `assembly.toml`：

```cmake
cmake_minimum_required(VERSION 3.31)
project(firmware C ASM)
find_package(Nexus CONFIG REQUIRED)
nexus_add_platform(ASSEMBLY "${CMAKE_CURRENT_SOURCE_DIR}/assembly.toml")
nexus_add_firmware(firmware SOURCES main.c LIBRARIES Nexus::Log)
```

源码 checkout 将 `Nexus_DIR` 指向其 `cmake/`，安装 SDK 指向 prefix 下的
`lib/cmake/Nexus/`；工具链必须在 `project()` 前选择。包发现不创建生产目标，
第二次创建装配明确拒绝。源码与安装包共同进入私有的唯一生产图。

Provider target 发布 `NEXUS_STARTUP_SOURCES` 与 `NEXUS_STARTUP_USAGE_TARGET`，
`Nexus::Platform` 的 `NEXUS_PROVIDER_TARGET` 指向它。固件入口创建每镜像独立的
启动 OBJECT，私有消费启动编译要求；不把厂商头和宏传播给应用。`Nexus::ABI` 提供
二进制要求，`Nexus::OS` 表示所选后端，最终运行库与链接策略只附着 image。

固件入口装入精确 startup、system、linker 和 ABI，不启动 scheduler 或产品 worker。
应用负责任务、stack／TCB、队列、Flash 区域与停机顺序。每个固件的私有启动对象
继承该调用目录的编译设置。同一装配可以在不同目录构建多个镜像。

开发编译缓存由 `NEXUS_COMPILER_CACHE=ON` 显式启用，默认仍为关闭。同一消费工程的
构建目录共用顶层源码目录下的 `build/compiler-cache`；安装的 SDK 源码保持只读。
可用 `NEXUS_COMPILER_CACHE_DIR` 指定其他位置。
namespace 绑定实际编译器内容、CPU／enum ABI、工具链与平台兼容策略；配置路由和
优化选项变化由 ccache 的逐命令、源码和头文件哈希处理。缓存保留严格 compilercheck、
空 sloppiness 和 `HASHDIR=true`；不同生成头路径或调试工作目录仍可能需要重新编译。

ARM 工具链在应用启用 CXX 时解析交叉 C++ 编译器。纯 C/ASM 工程可以使用
仅安装 C 编译器与所需 binutils 的环境；使用 size 的度量入口自行定位该工具。

| 位置 | 责任 |
|---|---|
| `Nexus.cmake` | 无装配副作用的公共 API |
| `platform/CMakeLists.txt` | 源码与安装 SDK 共用的私有生产图 |
| `platform/*.cmake` | 装配、目标策略、ABI、Provider、固件与 CPU runtime |
| `package/` | 可移位源码 SDK、导出和实际消费验证 |
| `presets/` | STM32 工程与显式主机测试 preset |
| `toolchains/` | 编译器选择；CPU 事实仍由严格配置决定 |

全部 vendor 留在仓库，默认构建只准备并验证选中依赖，不要求其他 SDK 已初始化。
`CMSISCore.cmake` 管理唯一锁定 Core include；产品不能用另一份 bundled Core 覆盖。
Native 只在 `NEXUS_TEST_SUPPORT=ON` 时从 `tests/support/native/` 载入，不接受生产
默认回退到主机模型。

Source SDK 是源码快照，按已选闭包提供实现和精确可选 host-support，不打包整个
`tests/` 或所有 vendor。完整源码模式命令、移动验证与资格见
[SDK 教程](../docs/guides/use-source-sdk.md)；当前结构见
[架构](../docs/explanation/platform-architecture.md)。

当前接入边界、B1–B9 任务及实际验证范围见
[构建架构](../docs/explanation/build-model.md)。
