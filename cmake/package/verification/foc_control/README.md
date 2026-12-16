# 单轴 FOC 组合消费

[main.c](main.c) 用合成数据计算一个控制周期。Axis 把有时限的电流参考交给
Drive，Current 按标定转换三相采样码。Drive 调用 Motor 计算电压，应用规划
相分流采样窗口，再把量化后的最终电压反馈给 Drive 和 Motor。实例、参数和
参考队列由应用持有。示例只用公开 C11 接口，编译时拒绝可见的厂商实现头。

[CMakeLists.txt](CMakeLists.txt) 显式链接 `Nexus::AxisControl`、
`Nexus::DriveControl` 和 `Nexus::CurrentControl`。固定三相分流只需
`Nexus::ModulationPhase`，无需编译单母线分流和拓扑分派。源码检出与搬移后
的 Source SDK 使用同一组目标，SDK 消费验证计划覆盖以下两条路径。

## 验证两种装配

在 SDK 外的空目录操作。将 `SDK_PREFIX` 设为含 `stm32f4`、`baremetal`
和 `--host-support` 的完整安装前缀绝对路径，准备 Python 3.11 以上、
CMake 3.31 以上、Ninja、主机 C11 编译器和 Arm GNU 工具链。仅在使用
不可发布的开发包时，为每次配置另加 `-DNEXUS_ALLOW_SOURCE_SDK_FIXTURE=ON`。

默认的 `native.toml` 在主机模型上运行，退出码 0 表示合成周期和平台启停成功。

```sh
sdk="$SDK_PREFIX/share/nexus/src"
cp -R "$sdk/cmake/package/verification/foc_control" ./foc
cmake -S foc -B native -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DNexus_DIR="$SDK_PREFIX/lib/cmake/Nexus" -DNEXUS_TEST_SUPPORT=ON
cmake --build native --target nexus_foc_control_consumer --parallel 1
./native/bin/nexus_foc_control_consumer
```

继续在同一目录使用 [f407.toml](f407.toml)。STM32F407VET6 只做交叉编译、
链接和镜像预算检查，结果见 `arm/bin/nexus_foc_control_consumer.resources.json`。

```sh
cmake -S foc -B arm -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DNexus_DIR="$SDK_PREFIX/lib/cmake/Nexus" \
  -DNEXUS_ASSEMBLY_FILE="$PWD/foc/f407.toml" \
  -DCMAKE_TOOLCHAIN_FILE="$sdk/cmake/toolchains/arm-gcc.cmake"
cmake --build arm --target nexus_foc_control_consumer --parallel 1
```

配置失败先核对完整包与装配，避免在安装目录内修改文件。运行失败按
`main.c` 返回码定位，预算失败查看资源报告。两条路径都不启动功率级会话，
不验证实板电机、电流传感器、采样孔径、中断延迟或栈水位。
验证结束后保留 SDK 和所需报告，可删除本次创建的 `foc`、`native` 和 `arm` 目录。
