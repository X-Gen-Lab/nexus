# Run F103 finite USART RX against the side-effectful DMA/USART model.
# Author: Nexus Team
set(f1_uart_dir "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f1")
function(f1_uart_rx_dma_test target part)
    nexus_google_test(
        ${target}
        SOURCES
            "${CMAKE_CURRENT_LIST_DIR}/uart_rx_dma_test.cpp"
            "${f1_uart_dir}/drivers/gpio/gpio.c"
            "${f1_uart_dir}/drivers/uart/uart.c"
            "${f1_uart_dir}/drivers/uart/uart_rx_dma.c"
        INCLUDES
            "${f1_uart_dir}"
            "${f1_uart_dir}/drivers/uart"
            "${NEXUS_SOURCE_DIR}/io/private"
        LIBRARIES Nexus::Arch Nexus::CoreTime Nexus::IOUART Nexus::IOStream Nexus::IODMA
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
        PRIVATE "-include${CMAKE_CURRENT_LIST_DIR}/model.h"
    )
endfunction()

f1_uart_rx_dma_test(
    stm32f103_uart_rx_dma_contracts
    STM32F103xB
    NEXUS_STM32F1_UART_DUPLEX=1
    NEXUS_STM32F1_UART_IRQ_BLOCKS=1
    NEXUS_STM32F1_UART_POLL=1
)
target_sources(
    stm32f103_uart_rx_dma_contracts
    PRIVATE
        "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f1/drivers/uart/poll.c"
        "${f1_uart_dir}/drivers/uart/uart_dma.c"
        "${f1_uart_dir}/drivers/uart/uart_duplex.c"
)

f1_uart_rx_dma_test(
    stm32f103_uart_circular_dma_contracts
    STM32F103xB
    NEXUS_STM32F1_UART_CIRCULAR_RX=1
)

f1_uart_rx_dma_test(
    stm32f103_uart4_circular_dma_contracts
    STM32F103xE
    NEXUS_STM32F1_UART4=1
    NEXUS_STM32F1_UART_CIRCULAR_RX=1
)

f1_uart_rx_dma_test(
    stm32f103_uart4_rx_duplex_dma_contracts
    STM32F103xE
    NEXUS_STM32F1_UART4=1
    NEXUS_STM32F1_UART_DUPLEX=1
)
target_sources(
    stm32f103_uart4_rx_duplex_dma_contracts
    PRIVATE
        "${f1_uart_dir}/drivers/uart/uart_dma.c"
        "${f1_uart_dir}/drivers/uart/uart_duplex.c"
)
