# Explicit uart behavior and private model dependencies.
# Author: Nexus Team
include(
    "${nexus_google_root}/soc/stm32/stm32f4/uart/stm32_uart_cold_factory.cmake"
)

include(
    "${nexus_google_root}/soc/stm32/stm32f4/uart/qiming_rs485_factory.cmake"
)

nexus_google_test(nexus_stm32_uart_dma_test STM32F4_LL SOURCES "${nexus_google_root}/soc/stm32/stm32f4/uart/stm32_uart_dma_test.cpp"
    "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4/drivers/uart/uart.c"
    LIBRARIES Nexus::NativeModel Nexus::Arch
    INCLUDES "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4"
)

target_include_directories(
    nexus_stm32_uart_dma_test
    SYSTEM
    PRIVATE
        "${NEXUS_SOURCE_DIR}/vendors/st/cmsis_device_f4/Include"
        "${NEXUS_CMSIS_CORE_INCLUDE_DIR}"
)

nexus_use_cmsis_core(nexus_stm32_uart_dma_test)

target_compile_definitions(
    nexus_stm32_uart_dma_test
    PRIVATE NEXUS_STM32_MODEL STM32F407xx
)

target_sources(
    nexus_stm32_uart_dma_test
    PRIVATE
        "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4/drivers/uart/uart_hardware.c"
        "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4/drivers/uart/uart_dma.c"
)

target_compile_options(
    nexus_stm32_uart_dma_test
    PRIVATE
        "-include${nexus_google_root}/soc/stm32/stm32f4/uart/stm32_uart_dma_model.h"
)

nexus_google_test(nexus_stm32_uart_receive_test STM32F4_LL
    SOURCES "${nexus_google_root}/soc/stm32/stm32f4/uart/stm32_uart_receive_test.cpp"
        "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4/drivers/uart/uart.c"
        "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4/drivers/uart/uart_hardware.c"
    "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4/drivers/uart/uart_dma.c"
        "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4/drivers/uart/uart_receive.c"
        "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4/drivers/uart/uart_duplex.c"
    LIBRARIES Nexus::NativeModel Nexus::IOUARTRS485 Nexus::Arch
    INCLUDES "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4"
)

target_include_directories(
    nexus_stm32_uart_receive_test
    SYSTEM
    PRIVATE
        "${NEXUS_SOURCE_DIR}/vendors/st/cmsis_device_f4/Include"
        "${NEXUS_CMSIS_CORE_INCLUDE_DIR}"
)

nexus_use_cmsis_core(nexus_stm32_uart_receive_test)

target_compile_definitions(
    nexus_stm32_uart_receive_test
    PRIVATE NEXUS_STM32_MODEL STM32F407xx
)

target_compile_options(
    nexus_stm32_uart_receive_test
    PRIVATE
        "-include${nexus_google_root}/soc/stm32/stm32f4/uart/stm32_uart_receive_model.h"
)

# The two probes inject different events into the same F407 UART model.
set(uart_model_root "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4")
add_library(nexus_f407_uart_model OBJECT)
nexus_google_sources(nexus_f407_uart_model STM32F4_LL
    SOURCES "${uart_model_root}/drivers/uart/uart.c"
    LIBRARIES Nexus::NativeModel Nexus::Arch
    INCLUDES "${uart_model_root}"
)
block()
    set(nexus_behavior_domain os)
    nexus_google_test(nexus_irq_wake_stm32_test STM32F4_LL
        SOURCES "${nexus_google_root}/os/irq_wake_stm32_test.cpp"
        LIBRARIES Nexus::NativeModel Nexus::Arch nexus_f407_uart_model
        INCLUDES "${uart_model_root}"
    )
endblock()
nexus_google_test(nexus_stm32_uart_stream_test STM32F4_LL
    SOURCES "${CMAKE_CURRENT_LIST_DIR}/stm32_uart_stream_test.cpp"
        "${uart_model_root}/drivers/uart/uart_stream.c"
    LIBRARIES Nexus::NativeModel Nexus::Arch nexus_f407_uart_model
    INCLUDES "${uart_model_root}"
)
foreach(
    unit
    nexus_f407_uart_model
    nexus_irq_wake_stm32_test
    nexus_stm32_uart_stream_test
)
    target_include_directories(
        ${unit}
        SYSTEM
        PRIVATE
            "${NEXUS_SOURCE_DIR}/vendors/st/cmsis_device_f4/Include"
            "${NEXUS_CMSIS_CORE_INCLUDE_DIR}"
    )
    nexus_use_cmsis_core(${unit})
    target_compile_definitions(${unit} PRIVATE NEXUS_STM32_MODEL STM32F407xx)
endforeach()

include("${nexus_google_root}/soc/stm32/stm32f4/uart/stm32_uart_hal.cmake")
