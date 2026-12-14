# Real F407 EXTI source with external register/NVIC write acknowledgements.
nexus_google_test(nexus_stm32_exti_test SOURCES "${nexus_google_root}/soc/stm32/stm32f4/gpio/stm32_exti_test.cpp"
    "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4/drivers/exti/exti.c"
    LIBRARIES Nexus::IOEXTI Nexus::Arch
    INCLUDES "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4"
)
target_include_directories(
    nexus_stm32_exti_test
    SYSTEM
    PRIVATE
        "${NEXUS_SOURCE_DIR}/vendors/st/cmsis_device_f4/Include"
        "${NEXUS_CMSIS_CORE_INCLUDE_DIR}"
)
nexus_use_cmsis_core(nexus_stm32_exti_test)
target_compile_definitions(
    nexus_stm32_exti_test
    PRIVATE STM32F407xx NEXUS_STM32_MODEL=1
)
target_compile_options(
    nexus_stm32_exti_test
    PRIVATE
        "-include${nexus_google_root}/soc/stm32/stm32f4/gpio/stm32_exti_model.h"
)

# EMR event mode has no IRQ producer; exercise its actual C owner separately.
nexus_google_test(nexus_stm32_exti_hardware_test STM32F4_LL
    SOURCES "${nexus_google_root}/soc/stm32/stm32f4/gpio/stm32_exti_hardware_test.cpp"
        "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4/drivers/exti/exti_hardware.c"
    LIBRARIES Nexus::IOEXTI Nexus::Arch
    INCLUDES "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4"
)
target_include_directories(
    nexus_stm32_exti_hardware_test
    SYSTEM
    PRIVATE "${NEXUS_SOURCE_DIR}/vendors/st/cmsis_device_f4/Include"
)
nexus_use_cmsis_core(nexus_stm32_exti_hardware_test)
target_compile_definitions(
    nexus_stm32_exti_hardware_test
    PRIVATE
        STM32F407xx
        nx_arch_is_privileged=nx_exti_hardware_privileged
        nx_arch_in_isr=nx_exti_hardware_in_isr
        nx_arch_irq_is_masked=nx_exti_hardware_masked
)
target_compile_options(
    nexus_stm32_exti_hardware_test
    PRIVATE
        "-include${nexus_google_root}/soc/stm32/stm32f4/gpio/stm32_exti_hardware_model.h"
)
