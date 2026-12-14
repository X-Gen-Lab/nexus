# Real provider isolation, including the normal STM32 NVIC path. Only external
# CPU/MMIO behavior is modeled; firmware and SDK consumers never enter here.
foreach(i2c_multi_family stm32f4)
    set(i2c_multi_target "nexus_${i2c_multi_family}_i2c_multi_controller_test")
    nexus_google_test(${i2c_multi_target} SOURCES "${nexus_google_root}/soc/stm32/stm32f4/i2c/i2c_multi_controller_test.cpp"
        "${nexus_google_root}/soc/stm32/stm32f4/i2c/i2c_instruction_barrier_model.c"
        "${NEXUS_SOURCE_DIR}/soc/stm32/common/i2c_v1_async/i2c_v1_async.c"
        "${NEXUS_SOC_SOURCE_${i2c_multi_family}}/drivers/i2c/i2c_async.c"
        "${NEXUS_SOC_SOURCE_${i2c_multi_family}}/drivers/i2c/i2c_cold.c"
        "${NEXUS_SOC_SOURCE_${i2c_multi_family}}/drivers/gpio/gpio.c"
        LIBRARIES Nexus::CoreTime Nexus::IOI2CAsync Nexus::IODMA
        INCLUDES "${NEXUS_SOURCE_DIR}/tests/integration/assemblies/multi_controller"
            "${NEXUS_SOURCE_DIR}/tests/support/arm/stm32f4"
            "${NEXUS_SOURCE_DIR}/soc/stm32/common/i2c_v1_async"
            "${NEXUS_SOC_SOURCE_${i2c_multi_family}}"
            "${NEXUS_SOC_SOURCE_${i2c_multi_family}}"
            "${NEXUS_SOURCE_DIR}/arch/include"
    )
    target_compile_options(
        ${i2c_multi_target}
        PRIVATE
            "-include${nexus_google_root}/soc/stm32/stm32f4/i2c/i2c_multi_controller_model.h"
    )
    target_sources(
        ${i2c_multi_target}
        PRIVATE
            "${nexus_google_root}/soc/stm32/stm32f4/i2c/stm32_i2c_storage_model.c"
    )
    include("${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4/sdk/STM32Official.cmake")
    nexus_stm32f4_official(${i2c_multi_target})
    target_include_directories(
        ${i2c_multi_target}
        SYSTEM
        PRIVATE "${NEXUS_SOURCE_DIR}/vendors/st/cmsis_device_f4/Include"
    )
    target_compile_definitions(
        ${i2c_multi_target}
        PRIVATE STM32F407xx NX_I2C_MULTI_STM32
    )
endforeach()
