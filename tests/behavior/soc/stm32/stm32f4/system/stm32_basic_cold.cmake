# Concrete basic C preparation without replacing the implementation under test.
nexus_google_test(nexus_stm32_basic_cold_test STM32F4_LL
    SOURCES "${nexus_google_root}/soc/stm32/stm32f4/system/stm32_basic_cold_test.cpp"
        "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4/drivers/gpio/gpio.c"
        "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4/drivers/adc/adc.c"
        "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4/drivers/flash/flash.c"
        "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4/drivers/watchdog/watchdog.c"
    LIBRARIES Nexus::CoreTime Nexus::IOFlash Nexus::IOGPIO Nexus::Arch
    INCLUDES "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4"
        "${NEXUS_SOURCE_DIR}/arch/include"
)
target_include_directories(
    nexus_stm32_basic_cold_test
    SYSTEM
    PRIVATE "${NEXUS_SOURCE_DIR}/vendors/st/cmsis_device_f4/Include"
)
nexus_use_cmsis_core(nexus_stm32_basic_cold_test)
# Inject only the CPU facts exercised here. Other Arch operations retain their
# real Native implementation without defining competing global Arch symbols.
target_compile_definitions(
    nexus_stm32_basic_cold_test
    PRIVATE
        STM32F407xx
        nx_arch_is_privileged=nx_basic_cold_privileged
        nx_arch_in_isr=nx_basic_cold_in_isr
        nx_arch_irq_is_masked=nx_basic_cold_masked
        nx_arch_dsb=nx_basic_cold_dsb
)
target_compile_options(
    nexus_stm32_basic_cold_test
    PRIVATE
        "-include${nexus_google_root}/soc/stm32/stm32f4/memory/stm32_basic_cold_flash_model.h"
)
