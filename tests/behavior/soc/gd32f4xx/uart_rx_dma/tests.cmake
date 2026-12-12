# The finite receiver exercises selected production C and pinned SPL.
set(nexus_behavior_domain "soc;gd32f4xx;uart;dma")
set(gd_rx_soc "${NEXUS_SOURCE_DIR}/soc/gd32/gd32f4xx")
set(gd_rx_sdk "${NEXUS_SOURCE_DIR}/vendors/gigadevice/gd32f4xx/Firmware")
set(gd_rx_spl "${gd_rx_sdk}/GD32F4xx_standard_peripheral")
set(gd_rx_models
    "${NEXUS_SOURCE_DIR}/tests/integration/providers/declarative_gd32f470/testing"
)
nexus_google_test(
    gd32f470_uart_rx_dma_test
    SOURCES
        "${CMAKE_CURRENT_LIST_DIR}/uart_rx_dma_test.cpp"
        "${gd_rx_soc}/drivers/uart/dma_rx.c"
        "${gd_rx_spl}/Source/gd32f4xx_dma.c"
        "${gd_rx_spl}/Source/gd32f4xx_rcu.c"
        "${gd_rx_spl}/Source/gd32f4xx_usart.c"
    LIBRARIES Nexus::IOUARTStream Nexus::IODMA Nexus::Arch
    INCLUDES
        "${gd_rx_soc}/drivers/uart"
        "${gd_rx_soc}/private"
        "${NEXUS_SOURCE_DIR}/io/private"
)
include("${NEXUS_SOURCE_DIR}/tests/cmake/CMSISHostModel.cmake")
nexus_use_cmsis_core(gd32f470_uart_rx_dma_test)
nexus_gd32_scs(gd32f470_uart_rx_dma_test)
target_compile_definitions(gd32f470_uart_rx_dma_test PRIVATE GD32F470)
target_include_directories(
    gd32f470_uart_rx_dma_test
    SYSTEM
    PRIVATE "${gd_rx_sdk}/CMSIS/GD/GD32F4xx/Include" "${gd_rx_spl}/Include"
)
target_compile_options(
    gd32f470_uart_rx_dma_test
    PRIVATE
        "-include${gd_rx_models}/system_model.h"
        "-include${CMAKE_CURRENT_LIST_DIR}/model.h"
)
# SPL's 32-bit masks target ILP32 while the host model uses LP64.
set_property(
    SOURCE
        "${gd_rx_spl}/Source/gd32f4xx_dma.c"
        "${gd_rx_spl}/Source/gd32f4xx_rcu.c"
        "${gd_rx_spl}/Source/gd32f4xx_usart.c"
    APPEND
    PROPERTY COMPILE_OPTIONS -Wno-conversion
)
