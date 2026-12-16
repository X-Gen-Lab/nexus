# One complete program exercises both PVD modes and the shared EXTI path.
nexus_google_test(nexus_stm32_pvd_test STM32F4_LL
    SOURCES "${nexus_google_root}/soc/stm32/stm32f4/system/stm32_pvd_test.cpp"
        "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4/drivers/exti/pvd.c"
        "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4/drivers/exti/exti.c"
    LIBRARIES Nexus::IOEXTI
    INCLUDES "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4"
        "${NEXUS_SOURCE_DIR}/arch/include"
)
target_include_directories(
    nexus_stm32_pvd_test
    SYSTEM
    PRIVATE
        "${NEXUS_SOURCE_DIR}/vendors/st/cmsis_device_f4/Include"
        "${NEXUS_CMSIS_CORE_INCLUDE_DIR}"
)
nexus_use_cmsis_core(nexus_stm32_pvd_test)
target_compile_definitions(
    nexus_stm32_pvd_test
    PRIVATE NEXUS_STM32_MODEL STM32F407xx
)
target_compile_options(
    nexus_stm32_pvd_test
    PRIVATE
        "-include${nexus_google_root}/soc/stm32/stm32f4/system/stm32_pvd_model.h"
)
