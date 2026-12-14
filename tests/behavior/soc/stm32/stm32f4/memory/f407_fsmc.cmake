# Real private FSMC owner and official LL; only MMIO/CPU boundaries are modeled.
nexus_google_test(nexus_f407_fsmc_test STM32F4_LL
    SOURCES "${nexus_google_root}/soc/stm32/stm32f4/memory/f407_fsmc_test.cpp"
        "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4/drivers/memory/fsmc.c"
        "${NEXUS_SOURCE_DIR}/vendors/st/stm32f4_hal/Src/stm32f4xx_ll_fsmc.c"
        "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4/drivers/memory/fsmc_nor.c"
        "${NEXUS_SOURCE_DIR}/io/src/api/flash_async.c"
        "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4/drivers/memory/fsmc_nand.c"
        "${NEXUS_SOURCE_DIR}/io/src/api/nand.c"
    LIBRARIES Nexus::CoreRequest Nexus::IOFlash Nexus::IOMemoryWindow Nexus::IOParallel16 Nexus::ILI9341
    INCLUDES "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4"
        "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4/sdk/hal_config/fsmc"
        "${NEXUS_SOURCE_DIR}/arch/include"
)
target_include_directories(
    nexus_f407_fsmc_test
    SYSTEM
    PRIVATE "${NEXUS_SOURCE_DIR}/vendors/st/cmsis_device_f4/Include"
)
nexus_use_cmsis_core(nexus_f407_fsmc_test)
target_compile_definitions(
    nexus_f407_fsmc_test
    PRIVATE
        STM32F407xx
        NEXUS_STM32_FSMC_MODEL=1
        nx_arch_is_privileged=nx_fsmc_privileged
        nx_arch_in_isr=nx_fsmc_in_isr
        nx_arch_irq_is_masked=nx_fsmc_masked
        nx_arch_dsb=nx_fsmc_dsb
)
target_compile_options(
    nexus_f407_fsmc_test
    PRIVATE
        "-include${nexus_google_root}/soc/stm32/stm32f4/memory/f407_fsmc_model.h"
)

# Real reset proof and runtime adoption share the same modeled external ports.
nexus_google_test(nexus_f407_fsmc_boot_test STM32F4_LL
    SOURCES "${nexus_google_root}/soc/stm32/stm32f4/memory/f407_fsmc_boot_test.cpp"
        "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4/drivers/memory/fsmc.c"
        "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4/drivers/memory/fsmc_boot.c"
        "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4/system/sram_boot.c"
        "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4/system/memory.c"
        "${NEXUS_SOURCE_DIR}/vendors/st/stm32f4_hal/Src/stm32f4xx_ll_fsmc.c"
    LIBRARIES Nexus::IOContract
    INCLUDES "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4"
        "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4/sdk/hal_config/fsmc"
        "${NEXUS_SOURCE_DIR}/arch/include"
)
target_include_directories(
    nexus_f407_fsmc_boot_test
    SYSTEM
    PRIVATE "${NEXUS_SOURCE_DIR}/vendors/st/cmsis_device_f4/Include"
)
nexus_use_cmsis_core(nexus_f407_fsmc_boot_test)
target_compile_definitions(
    nexus_f407_fsmc_boot_test
    PRIVATE
        STM32F407xx
        NEXUS_STM32_FSMC_MODEL=1
        NEXUS_STM32_MEMORY_MODEL=1
        nx_arch_is_privileged=nx_fsmc_privileged
        nx_arch_in_isr=nx_fsmc_in_isr
        nx_arch_irq_is_masked=nx_fsmc_masked
        nx_arch_dsb=nx_fsmc_dsb
)
target_compile_options(
    nexus_f407_fsmc_boot_test
    PRIVATE
        "-include${nexus_google_root}/soc/stm32/stm32f4/memory/f407_fsmc_boot_model.h"
)

target_compile_definitions(nexus_f407_fsmc_test PRIVATE NEXUS_STM32_FSMC_NAND=1)
target_compile_options(nexus_f407_fsmc_test PRIVATE -ffunction-sections)
target_link_options(nexus_f407_fsmc_test PRIVATE -Wl,--gc-sections)
