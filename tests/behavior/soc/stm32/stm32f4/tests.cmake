# One directory scope preserves each reviewed private model context.
# Author: Nexus Team
# F407 UART probes have different MMIO preludes. Only the independent
# DMA and RCC objects share a compiler context across these executables.
include("${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4/sdk/STM32Official.cmake")
add_library(nexus_f407_uart_support STATIC)
target_compile_definitions(nexus_f407_uart_support PRIVATE STM32F407xx)
nexus_stm32f4_dma_hal(nexus_f407_uart_support)
nexus_stm32f4_rcc_hal(nexus_f407_uart_support)

foreach(
    nexus_behavior_group
    pwm_adc
    dac
    system
    crc
    crypto
    graphics
    audio_video
    i2c
    uart
    adc
    memory
    rtc
    sdio
    spi
    shared
    usb
    can
    timer
    ethernet
    dma
    gpio
    watchdog
    entropy
)
    set(nexus_behavior_domain "soc;stm32f4;${nexus_behavior_group}")
    include("${CMAKE_CURRENT_LIST_DIR}/${nexus_behavior_group}/tests.cmake")
endforeach()
