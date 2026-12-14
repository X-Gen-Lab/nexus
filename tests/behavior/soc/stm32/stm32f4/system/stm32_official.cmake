# The production F407 entry points execute against official register structs.
# Only silicon driver translation units receive the host CPU primitive port.
# Shared targets may also contain GD CPU-model sources; their SDK stays isolated.
foreach(
    driver
    gpio/gpio
    uart/uart
    uart/uart_dma
    spi/spi
    spi/spi_dma
    i2c/i2c
    timer/timer
    watchdog/watchdog
    adc/adc
    adc/adc_stream
    adc/adc_continuous
)
    set_property(
        SOURCE "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4/drivers/${driver}.c"
        APPEND
        PROPERTY
            COMPILE_OPTIONS
                "-include${nexus_google_root}/soc/stm32/stm32f4/shared/stm32_official_model.h"
    )
endforeach()

nexus_google_test(nexus_stm32_official_test STM32F4_LL SOURCES "${nexus_google_root}/soc/stm32/stm32f4/system/stm32_official_test.cpp"
    "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4/drivers/gpio/gpio.c"
    "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4/drivers/uart/uart.c"
    LIBRARIES Nexus::NativeModel Nexus::Arch
    INCLUDES "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4"
)
target_include_directories(
    nexus_stm32_official_test
    SYSTEM
    PRIVATE
        "${NEXUS_SOURCE_DIR}/vendors/st/cmsis_device_f4/Include"
        "${NEXUS_CMSIS_CORE_INCLUDE_DIR}"
)
nexus_use_cmsis_core(nexus_stm32_official_test)
target_compile_definitions(
    nexus_stm32_official_test
    PRIVATE NEXUS_STM32_MODEL STM32F407xx NX_STM32_GPIO_LATCH_MODEL
)

nexus_google_test(nexus_stm32_watchdog_test STM32F4_LL SOURCES "${nexus_google_root}/soc/stm32/stm32f4/watchdog/stm32_watchdog_test.cpp"
    "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4/drivers/watchdog/watchdog.c"
    LIBRARIES Nexus::IOContract Nexus::Arch
    INCLUDES "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4"
)
target_include_directories(
    nexus_stm32_watchdog_test
    SYSTEM
    PRIVATE
        "${NEXUS_SOURCE_DIR}/vendors/st/cmsis_device_f4/Include"
        "${NEXUS_CMSIS_CORE_INCLUDE_DIR}"
)
nexus_use_cmsis_core(nexus_stm32_watchdog_test)
target_compile_definitions(
    nexus_stm32_watchdog_test
    PRIVATE NEXUS_STM32_MODEL STM32F407xx
)

# Fixed-address mapping is an explicit Linux register reference requirement.
# The selected target executes all cases in every normal Native Google gate.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set(hal_reference
        "${NEXUS_SOURCE_DIR}/tests/integration/providers/stm32_hal_reference"
    )
    nexus_google_test(nexus_stm32_hal_reference
        SOURCES "${hal_reference}/reference_test.cpp"
    )
    include("${hal_reference}/reference.cmake")
    nexus_stm32_hal_reference(nexus_stm32_hal_reference)
endif()
