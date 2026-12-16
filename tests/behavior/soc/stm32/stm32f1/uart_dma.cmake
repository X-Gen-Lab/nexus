# Run F103 finite USART TX against the side-effectful DMA/USART model.
# Author: Nexus Team
function(f1_uart_dma_test target part)
    set(f1_uart_dir "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f1")
    nexus_google_test(
        ${target}
        SOURCES
            "${CMAKE_CURRENT_LIST_DIR}/uart_dma_test.cpp"
            "${f1_uart_dir}/drivers/gpio/gpio.c"
            "${f1_uart_dir}/drivers/uart/uart.c"
            "${f1_uart_dir}/drivers/uart/uart_dma.c"
        INCLUDES
            "${f1_uart_dir}"
            "${f1_uart_dir}/drivers/uart"
            "${NEXUS_SOURCE_DIR}/io/private"
        LIBRARIES Nexus::Arch Nexus::CoreTime Nexus::IOUART Nexus::IODMA
    )
    nexus_use_cmsis_core(${target})
    target_include_directories(
        ${target}
        SYSTEM
        PRIVATE
            "${NEXUS_SOURCE_DIR}/vendors/st/cmsis_device_f1/Include"
            "${NEXUS_SOURCE_DIR}/vendors/st/stm32f1_hal/Inc"
    )
    target_compile_definitions(${target} PRIVATE ${part} ${ARGN})
    target_compile_options(
        ${target}
        PRIVATE "-include${CMAKE_CURRENT_LIST_DIR}/uart_dma_model.h"
    )
endfunction()

f1_uart_dma_test(stm32f103_uart_dma_contracts STM32F103xB)
f1_uart_dma_test(stm32f103_uart4_tx_dma_contracts STM32F103xE NEXUS_STM32F1_UART4=1)
