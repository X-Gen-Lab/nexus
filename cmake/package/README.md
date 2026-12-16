# 可移位源码 SDK

当前版本为 Nexus 1.0.0，版本值不建立发布、软件或硬件资格。消费者拥有装配、应用、
编译器／ABI、工作任务与资源预算；vendor 头和具体 provider 状态私有，不导出通用
预编译 MCU ABI 或应用生成器。版本唯一权威是
`dependencies/platform-compatibility.json`；CMake、生成头、安装包从它派生。
source interface epoch 与 assembly schema 分别计代，均读取上述兼容文件，
不在本页复制计代值，也不随语义版本自动改变。

## 打包与消费

`find_package(Nexus)` 完整验证所选安装包并加载公共 API，不解析装配或创建生产目标。
应用随后显式调用 `nexus_add_platform(ASSEMBLY ...)`，源码与安装包进入同一私有生产图。
发现与创建是独立消费边界，后续创建仍检查当前字节；重复发现、Runtime 和直接 SDK
入口也保留各自身份检查。应用构建工具先验证 SDK，再判断既有 Ninja 图是否可复用。
输入身份相同的热构建保留生成文件，不用持久成功标记跳过完整性检查。

从已初始化、干净、已提交检出执行：

```sh
python cmake/package/package_source_sdk.py --source . --output /tmp/nexus-sdk
```

默认包范围由 `dependencies/platform-compatibility.json` 的
`source_sdk.default_package_manifests` 明确选择。新增 SoC 包不会自动扩大 SDK；需要
其他包时，重复传入 `--package <包 ID>`。选版、依赖与导出均针对 `--source` 指定的
输入根，安装验证使用 manifest 中记录的 `profile.packages`，不发现额外库存。

每个选中家族的 `package.json` 在 `exports.verification_files` 列出随包交付的
独立合同样本。该列表接受 `tests/integration/` 下的精确文件。SDK 按所选包取并集。
家族声明 `facts.device_catalog` 时，打包器从目录内的供应商别名、路径和文件锁取得
必备器件头与启动文件。增加同 IP 料号时维护家族事实；补充新的公开消费样本时，
把样本加入该包的导出清单。可在搬迁后的 SDK 中用精确料号链接一个应用，再在独立
副本中删掉该料号的启动文件执行 `--verify`，核验正常路径和失败诊断。

包记录源码 commit／tree、每个文件摘要、所选依赖 commit／tree 和许可通知。
受审导入仍按当前 provider 声明精确验证；默认 STM32F4 使用锁定 Git 依赖。
完整消费者归档显式包含 stm32f1、stm32f4、gd32f403 和 gd32f4xx 四个包，
按包校验供应商导入和锁定依赖。Native 模型控制头仅随显式 host 支撑导出，
普通 MCU 包不携带这些测试端口。安装 CMake 在配置前验证全部字节；修改、缺失、
额外或 symlink 文件拒绝。
准备／校验不下载缺失依赖。dirty 源仅可用 `--development-fixture` 生成不可发布包，
消费者需显式 `NEXUS_ALLOW_SOURCE_SDK_FIXTURE=ON`，不建立发行资格。

移动完整 prefix，再从独立工程消费：

```cmake
cmake_minimum_required(VERSION 3.31)
project(my_device LANGUAGES C ASM)
find_package(Nexus 1.0.0 EXACT CONFIG REQUIRED)
nexus_add_platform(ASSEMBLY "${CMAKE_CURRENT_SOURCE_DIR}/assembly.toml")
nexus_add_firmware(my_device SOURCES main.c)
```

```sh
cmake -S . -B build -G Ninja \
  -DNexus_DIR=/relocated/nexus-sdk/lib/cmake/Nexus \
  -DCMAKE_TOOLCHAIN_FILE=/relocated/nexus-sdk/share/nexus/src/cmake/toolchains/arm-gcc.cmake
cmake --build build
```

装配明确选择 Board、part、clock、backend、controller mode、endpoint 与预算。
Board 相对路径相对于装配，即使位于 SDK 外；`NEXUS_EXPECTED_SOURCE_REVISION`
可固定消费方已审版本。Native 使用 host 编译器，不传 ARM toolchain。

源码 checkout 使用其 `cmake/` 作为 `Nexus_DIR`，安装 SDK 使用 prefix 下的
`lib/cmake/Nexus/`。工具链在 `project()` 前选定，每个构建目录只有一套装配和工具链。
应用不强制关闭平台测试或 workload，也不维护两条源码／安装 SDK 装配路径。

`Nexus::Core`／`Arch`／`IO`／`Platform` 与可选组件、OS target 各自导出依赖。
`Nexus::ABI` 表示二进制要求，`Nexus::OS` 表示所选后端。Provider 私有启动 usage
由每镜像独立 startup OBJECT 消费，不向应用传播厂商头和器件宏。
CPU Runtime 通过 `nexus_add_runtime(ASSEMBLY ...)` 显式创建；应用拥有启动与链接，
MCU 自建 executable 须调用 `nexus_apply_firmware_policy(target)` 再链接
`Nexus::Runtime`。其独立责任见[构建架构](../../docs/explanation/build-model.md)。

`nexus_add_firmware` 链接显式源码、选定组件、startup、生成绑定与 linker 输入，
不创建 main／任务／scheduler。应用调用 `nx_platform_start`，使用生成
`nexus_factory_strong.h`，例如 `nx_factory_gpio_ref(NX_GPIO_REF_LED0)`。
C11／C++17 拒绝跨类别引用、controller 传 endpoint getter 和裸 scalar ID；getter
只返回共享只读方法表与独立可变 context，不分配、不启动硬件。
`nx_binding_<id>`／`nx_device_<id>` 仍是固定类型别名，启动顺序由应用明确拥有。

每个包都有 strong header，不要求 `[factory]`。该表仅接受可选布尔 `capabilities`，
true 输出 metadata，`factory.strong` 未知并拒绝。旧 scalar getter 仍可用，二者
返回同一静态对象，没有额外运行层。

选择 `capabilities=true` 时，metadata 查找也使用同类强类型引用，例如
`nx_factory_gpio_capability_ref(NX_GPIO_REF_LED0)`；未选择时不生成该 getter。
它返回原有不可变 metadata，不复制记录或增加另一套查找表。旧 scalar switch
仍是唯一底层实现，不能将消费者迁移描述为数字入口已经全部删除。

MCU 输出 ELF／BIN／map／资源报告，ELF 绑定配置摘要和真实向量。精确 CPU facts
决定指令、FPU、float／enum ABI，目标传递相同参数。C++ 消费采用自己的嵌入式
runtime 策略，已测路径例如 `-fno-exceptions -fno-rtti`。
`tests/integration/sdk/test_source_sdk.py` 对真实包做含空格路径搬移、篡改／身份拒绝、
独立 Native C／C++ 执行及 F407 ARM startup／linker／资源检查；每次结果绑定实际
执行的源码与消费者，不证明其他 MCU 家族或实板。

实际资产清单和执行收条标识 SDK、工具、依赖许可与结果；最低 Python／CMake
声明不表示所有 host 已验证。维护的已执行 host 为 Linux，HIL 为 `not_executed`。
历史候选保留原身份，[0.1.0 范围](https://github.com/X-Gen-Lab/nexus/blob/83a27dfbee4e8fbf4d35875b1e9db85af7516eec/docs/status/release-0.1.0.md)不资格化新版本。

## 当前源码接口代际

当前开发快照的语义版本、factory／source interface epoch 和 SDK manifest 格式
均从 `dependencies/platform-compatibility.json` 读取。各协议分别计代，消费者要求
精确源码一致；全部调用者、face／ops、factory 和 provider 必须使用该源码重新编译。
当前消费步骤见[SDK 使用](../../docs/guides/use-source-sdk.md)，格式和准入条件见
[SDK 格式合同](../../docs/reference/contracts/sdk-format.md)。

SDK manifest 的 `source_exports.members` 保存从选中包导出范围与精确源树派生的
文件成员；`source_exports.packages` 标识相应包 manifest。它们不另建 CMake 源码图，
也不证明可同时重写所有声明的来源可信。安装验证要求成员齐全、逐文件摘要匹配、
供应商锁一致，并检查完整 prefix 的移动与消费边界。

供应商来源由 `tools/maintenance/source_catalogue.py` 关联到已审查的锁和许可证。
`tools/nexus_tooling/packages/suppliers.py` 按所选依赖投影同一份导出集合，供准备和
安装验证使用。CMSIS Core 与 FreeRTOS 的锁分别位于
`dependencies/cmsis-core.lock.json` 和 `dependencies/freertos.lock.json`。
它们绑定对应 gitlink 的提交、树和逐文件内容。FreeRTOS 保留受维护的内建端口，
嵌套获取的来源审查仍由独立的 transport 锁负责。器件头与启动文件来自所选家族的
器件目录。扩展已审查的供应商范围时，同步审查锁、来源目录记录和实际消费者。

每次验证重新读取清单和全部来源，并复核文件及目录身份。一次验证内，导出声明、
归属核对和载荷读取共用同一前缀内的成员路径。所选包共用同一路径的祖先集合，
各包分别判断自己的导出根和排除项。每次读取前后仍检查各级路径和文件身份，
结束时复查内容和完整目录。校验结果不写入缓存。搬迁需在两次调用之间移动整个
前缀，消费期间由调用者保持输入稳定。

## 完整安装消费者验证

发行自动化验证已有可发布 prefix，不使用开发 opt-in：

上方默认导出是精简裸机包。[完整维护消费者计划](../../tools/maintenance/consumer_profiles.py)
需要显式 host 支撑、FreeRTOS 和所用组件的供应方。从干净、已提交的完整检出执行：

```sh
NEXUS_BUILD_JOBS=2 python scripts/ci/sdk_consumers.py --all --allow-network \
  --output build/quality/sdk-consumers
```

入口从维护消费者的装配声明及显式 CMake helper 需求选择供应方，准备依赖、导出并
搬迁临时 SDK，再执行完整计划。未被消费者选择的库存不进入这份 SDK。产品交付的
独立范围见[维护者发布流程](../../docs/development/sdk-publishing.md)。
已有满足完整计划的可发布 prefix 时，也可直接验证：

```sh
python cmake/package/verify_consumers.py \
  --prefix /relocated/nexus-sdk --output build/installed-sdk-check
```

`--parallel N` 是总 consumer job 预算，未指定依次继承 `NEXUS_BUILD_JOBS`、
`CMAKE_BUILD_PARALLEL_LEVEL`，两者皆无时为 `2`。显式值优先；多个独立调用需外部
分配额度，不是全局 CPU semaphore。每个 compiler build 只用一个 job，`--parallel 1`
保留串行。各 consumer 都重新验证源码；失败先取消并 join 所有已启动工作，再写
最终失败报告。

`verification.json` 和逐命令日志记录实际参数／退出码。开发 fixture、缺工具、
编译／运行／链接失败、私有 include 泄漏或资源／配置绑定失败均拒绝。SDK 和输出
必须为无 symlink 的 canonical 路径，互不包含。准入失败不改 SDK 或旧报告，只向
stderr 写诊断；只允许失效已准入的自有输出目录。

基础 C、C++ 工程在各自的 `base_image` 内记录两个程序、编译数据库与有效配置
的摘要，ARM 另记录 BIN、map 和资源报告。完整验收要求 `consumer_policy` 与
当前消费计划一致，并核对每个目标的实际文件。旧报告只能随原版本解读。

在同一来源、工具链和并发下用不同的输出目录分别执行冷建与重复构建。可用以下
命令统计真实消费回执，或单独定位一次整包校验的开销。前者分列配置与构建的
累计命令时间，后者仅测量准入步骤。两者都不能代替重新执行独立消费者。

```sh
python tools/dev/dev.py timings build/quality/sdk-consumers
sdk=/relocated/nexus-sdk/share/nexus/src
python -B -m cProfile -s cumtime "$sdk/cmake/package/package_source_sdk.py" --verify "$sdk"
```

包带格式和注释策略，但 `find_package` 不向消费者 Git 安装 hook。TOML reader、
typed resolver／factory、维护 assembly 和来源 lock 属于 SDK；host googletest、
它的许可和 contract binary 不属于固件 payload。消费 configure 不下载测试依赖，
需要平台测试时使用完整检出，安装 SDK 明确不提供那些合同 target。

## 器件与执行窗口消费者

当前版本化消费计划由 [consumer_profiles.py](../../tools/maintenance/consumer_profiles.py)
唯一维护，枚举基础、所选模式及服务／器件／镜像／家族消费者。Native 消费者仅使用显式主机支撑；外置 provider 生命周期合同由完整检出的
`tests/integration/providers/external_provider/` 维护，不属于安装 SDK 消费计划。ARM 消费者选择
已声明的精确器件。每个源码／构建根和链接镜像都必须实际执行，计划结构本身不代表通过。
家族消费者复用 `tests/integration/assemblies/stm32f4_family/` 的 HSI16／内部 CRC 装配与同一公共
consumer，新 IP 使用其各自已维护的软件装配。F407 借用 RX、Native／F407 MCUboot
Control 及独立 F407 完整引导镜像沿同一计划维护，不在本页复制消费者计数或版本号。
开发 SDK 的局部结果不能代替最终 clean-source 包的完整消费验证；历史结果保留
原源码与配置身份，不转换为当前支持。

TMP117 组合显式链接 `Nexus::TMP117I2C`，调用者持有完全结清的软件 I2C endpoint，
并使用六个公共组件函数。Native 实际执行有界的正向采样与清理；F407 使用同一软件
模型并实际链接启动代码、生成绑定，再执行资源与 provider 保留检查，不在 MCU
运行。两者均不证明真实传感器、PCB 或总线支持。两个公共头文件、两个 C 源文件和
CMake 目标列为 SDK 必需内容；未选择的器件代码仍可由链接器移除。

镜像参考从 SDK 复制唯一装配与物理布局，复用既有链接／资源门禁验证派生执行窗口、
向量、ELF LOAD 和边界。512 字节前缀与 1,024 字节尾部只保留空间，不提供元数据
格式、引导器、签名或镜像切换。该配置不选择 I/O face，因此 provider 保留观察
不适用；报告仍绑定源码、布局、配置、ELF 和已检查资源。三个工程均检查实际
C11／CPU／枚举 ABI 编译参数与公共头文件边界；ARM 拒绝链接 libc heap 和 C++
运行时。Native 的 heap 使用保持未评估，不借用 ARM 的结论。

借用 RX 组合精确持有两个 slot 和四个 piece 记录，只选择两个 512 字节备用 pbuf。
通用应用翻译单元仅见 Nexus 不透明接口；组合层显式链接所选 Storage 目标。
ARM 参考仅建立链接与资源观察，没有物理 MAC／PHY、报文执行、可用随机源，
也没有实测栈峰值或时序。

MCUboot Control 使用官方 trailer 公共实现。Native 在公开的非持久 NOR 模型上
实际执行 NONE→PERMANENT 控制：两个完整 4,096 字节擦除扇区、四字节编程单元，
同一时基上的一个有限操作 deadline。这不认证候选镜像。F407 Control 使用 NULL
操作，意外执行也不能修改 Flash；空装配不适用 provider 保留观察。完整引导作为
独立 ARM 镜像，保留官方验证与复制代码、明确署名的上游公开测试密钥，以及由唯一
布局派生的区域。它只提供链接证据，未执行镜像认证、Flash 修改、跳转、复位、
回滚或实板验证，不提供生产密钥。

选择对应组件时，锁定 lwIP／MCUboot 的受审源码／许可闭包、组件 helper、通用与
显式头文件、标准消费输入均是所选 SDK 的必需内容；默认精简包不继承这些供应方。
MCUboot CLI 先调用完整 SDK 验证器，局部源码 hash 检查不能单独准入不完整 SDK。
ARM 继续检查实际 C11／CPU／
枚举参数并拒绝链接 libc heap／C++ 运行时；Native heap 仍未评估。必须实际执行
当前完整计划后才能形成软件资格。

在干净的已提交检出上，本地和 CI 共用同一个按变更验证入口。指定两次提交的比较基线后，它选择工作、导出当前 HEAD、搬迁到独立路径，核对源码 SHA，再运行真实消费者。普通、无关的 MCU 私有 C 修改沿用 ARM 门禁。

```sh
python scripts/ci/sdk_consumers.py --base origin/main --plan
python scripts/ci/sdk_consumers.py --base origin/main --output build/quality/sdk-consumers
python scripts/ci/sdk_consumers.py --all --output build/quality/sdk-consumers-full
```

按需验证独立消费者时，使用已导出并搬迁的 SDK 和独立输出目录。下面的命令会按现有消费计划运行 Native 和 F407 两条 TMP117 链，并在消费前后校验 SDK 完整性。每个变更路径可重复提供，重命名需包含两侧。公共输入、未知变更或依赖锁改动会扩大到完整计划。

```sh
python cmake/package/verify_consumers.py --prefix "$sdk" --output "$reports" \
    --changed-path components/devices/tmp117/src/tmp117.c
```

也可以重复传入 `--consumer "native tmp117"` 和 `--consumer "f407 tmp117"` 指定名称。未给出筛选参数时执行全部消费者，`verification.json` 中的 `scope` 与 `selection_reason` 记录实际执行范围和原因。
