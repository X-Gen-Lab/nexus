# Run the production GPIO, USART0 and TIMER1 paths with real GD32F4xx SPL.
set(nexus_behavior_domain "soc;gd32f4xx")
set(gd4_soc "${NEXUS_SOURCE_DIR}/soc/gd32/gd32f4xx")
set(gd4_sdk "${NEXUS_SOURCE_DIR}/vendors/gigadevice/gd32f4xx/Firmware")
set(gd4_spl "${gd4_sdk}/GD32F4xx_standard_peripheral")
set(gd4_models
    "${NEXUS_SOURCE_DIR}/tests/integration/providers/declarative_gd32f470/testing"
)
nexus_google_test(
    gd32f4xx_gpio_uart_test
    SOURCES
        "${gd4_models}/driver_test.cpp"
        "${gd4_soc}/drivers/gpio/gpio.c"
        "${gd4_soc}/drivers/uart/uart.c"
        "${gd4_spl}/Source/gd32f4xx_gpio.c"
        "${gd4_spl}/Source/gd32f4xx_usart.c"
        "${gd4_spl}/Source/gd32f4xx_rcu.c"
    LIBRARIES Nexus::IO Nexus::Arch
    INCLUDES "${gd4_soc}/private"
)
nexus_google_test(
    gd32f4xx_system_test
    SOURCES
        "${gd4_models}/system_test.cpp"
        "${gd4_soc}/system/system.c"
        "${gd4_spl}/Source/gd32f4xx_gpio.c"
        "${gd4_spl}/Source/gd32f4xx_rcu.c"
        "${gd4_spl}/Source/gd32f4xx_timer.c"
    LIBRARIES Nexus::IO Nexus::Arch
    INCLUDES "${gd4_soc}/private"
)
include("${NEXUS_SOURCE_DIR}/cmake/platform/CMSISCore.cmake")
foreach(gd4_target IN ITEMS gd32f4xx_gpio_uart_test gd32f4xx_system_test)
    nexus_use_cmsis_core(${gd4_target})
    target_compile_definitions(${gd4_target} PRIVATE GD32F470)
    target_include_directories(
        ${gd4_target}
        SYSTEM
        PRIVATE "${gd4_sdk}/CMSIS/GD/GD32F4xx/Include" "${gd4_spl}/Include"
    )
    target_compile_options(
        ${gd4_target}
        PRIVATE
            -ffunction-sections
            -fdata-sections
            "$<$<COMPILE_LANGUAGE:C>:-Wno-int-to-pointer-cast>"
    )
    target_link_options(${gd4_target} PRIVATE -Wl,--gc-sections)
endforeach()
target_compile_options(
    gd32f4xx_gpio_uart_test
    PRIVATE "-include${gd4_models}/model.h"
)
target_compile_options(
    gd32f4xx_system_test
    PRIVATE "-include${gd4_models}/system_model.h"
)
target_compile_definitions(
    gd32f4xx_system_test
    PRIVATE
        NX_GD32_GPIOA_SELECTED=1
        NX_GD32_GPIOD_SELECTED=1
        NX_GD32_UART_SELECTED=1
)
target_link_options(
    gd32f4xx_system_test
    PRIVATE -Wl,--wrap=timer_interrupt_flag_clear
)
# The unchanged 32-bit SPL uses unsigned-long masks on the LP64 native host.
set_property(
    SOURCE
        "${gd4_spl}/Source/gd32f4xx_gpio.c"
        "${gd4_spl}/Source/gd32f4xx_usart.c"
        "${gd4_spl}/Source/gd32f4xx_rcu.c"
        "${gd4_spl}/Source/gd32f4xx_timer.c"
    APPEND
    PROPERTY COMPILE_OPTIONS -Wno-conversion
)
