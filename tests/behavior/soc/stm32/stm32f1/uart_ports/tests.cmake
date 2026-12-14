# Exercise the F103 USART1/2/3 and UART4/5 independent IRQ owners.
# Author: Nexus Team
set(f1_uart_ports_dir "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f1")
nexus_google_test(
    stm32f103_uart_ports_contracts
    SOURCES
        "${CMAKE_CURRENT_LIST_DIR}/ports_test.cpp"
        "${f1_uart_ports_dir}/drivers/gpio/gpio.c"
        "${f1_uart_ports_dir}/drivers/uart/uart.c"
    INCLUDES "${f1_uart_ports_dir}" "${NEXUS_SOURCE_DIR}/io/private"
    LIBRARIES Nexus::Arch Nexus::CoreTime Nexus::IOGPIO Nexus::IOUART
)
nexus_use_cmsis_core(stm32f103_uart_ports_contracts)
target_include_directories(
    stm32f103_uart_ports_contracts
    SYSTEM
    PRIVATE
        "${NEXUS_SOURCE_DIR}/vendors/st/cmsis_device_f1/Include"
        "${NEXUS_SOURCE_DIR}/vendors/st/stm32f1_hal/Inc"
)
target_compile_definitions(
    stm32f103_uart_ports_contracts
    PRIVATE
        STM32F103xE
        NEXUS_STM32F1_UART1=1
        NEXUS_STM32F1_UART3=1
        NEXUS_STM32F1_UART4=1
        NEXUS_STM32F1_UART5=1
        "NEXUS_STM32F1_UART_WIRE=(1U << NX_UART_WIRE_ASYNCHRONOUS)"
)
target_compile_options(
    stm32f103_uart_ports_contracts
    PRIVATE "-include${CMAKE_CURRENT_LIST_DIR}/model.h"
)
