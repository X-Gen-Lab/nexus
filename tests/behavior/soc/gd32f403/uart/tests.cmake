# GD32F403 USART0 with distinct register and NVIC storage.
set(gd403_uart_package "${NEXUS_SOURCE_DIR}/soc/gd32/gd32f403")
set(gd403_uart_sdk "${NEXUS_SOURCE_DIR}/vendors/gigadevice/gd32f403/Firmware")
set(gd403_uart_spl "${gd403_uart_sdk}/GD32F403_standard_peripheral")
nexus_google_test(nexus_gd32f403_uart_test
    SOURCES "${CMAKE_CURRENT_LIST_DIR}/uart_test.cpp"
        "${gd403_uart_package}/uart_route.c"
        "${gd403_uart_package}/../common/uart/uart.c"
        "${gd403_uart_spl}/Source/gd32f403_gpio.c"
        "${gd403_uart_spl}/Source/gd32f403_rcu.c"
        "${gd403_uart_spl}/Source/gd32f403_usart.c"
    LIBRARIES Nexus::CoreTime Nexus::IOUART Nexus::Arch
    INCLUDES "${gd403_uart_package}" "${gd403_uart_package}/../common/uart"
)
target_include_directories(
    nexus_gd32f403_uart_test
    SYSTEM
    PRIVATE
        "${gd403_uart_sdk}/CMSIS/GD/GD32F403/Include"
        "${gd403_uart_spl}/Include"
)
include("${NEXUS_SOURCE_DIR}/cmake/platform/CMSISCore.cmake")
nexus_use_cmsis_core(nexus_gd32f403_uart_test)
target_compile_definitions(nexus_gd32f403_uart_test PRIVATE GD32F403)
target_compile_options(
    nexus_gd32f403_uart_test
    PRIVATE "-include${CMAKE_CURRENT_LIST_DIR}/../system/nvic_model.h"
)
set_property(
    SOURCE
        "${gd403_uart_spl}/Source/gd32f403_gpio.c"
        "${gd403_uart_spl}/Source/gd32f403_usart.c"
    APPEND
    PROPERTY COMPILE_OPTIONS -Wno-conversion
)
