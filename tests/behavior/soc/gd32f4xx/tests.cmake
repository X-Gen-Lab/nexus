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
        "${gd4_soc}/../common/uart/uart.c"
        "${gd4_spl}/Source/gd32f4xx_gpio.c"
        "${gd4_spl}/Source/gd32f4xx_usart.c"
        "${gd4_spl}/Source/gd32f4xx_rcu.c"
    LIBRARIES Nexus::IO Nexus::Arch
    INCLUDES "${gd4_soc}/private"
)
target_compile_definitions(gd32f4xx_gpio_uart_test PRIVATE NX_GD32_USART0_LIN=1)
nexus_google_test(
    gd32f4xx_system_test
    SOURCES
        "${gd4_models}/system_test.cpp"
        "${CMAKE_CURRENT_LIST_DIR}/reset_test.cpp"
        "${gd4_soc}/system/system.c"
        "${gd4_spl}/Source/gd32f4xx_gpio.c"
        "${gd4_spl}/Source/gd32f4xx_rcu.c"
        "${gd4_spl}/Source/gd32f4xx_timer.c"
    LIBRARIES Nexus::IO Nexus::Arch
    INCLUDES "${gd4_soc}/private"
)
nexus_google_test(
    gd32f4xx_spi_test
    SOURCES
        "${CMAKE_CURRENT_LIST_DIR}/spi_test.cpp"
        "${gd4_soc}/drivers/spi/spi.c"
        "${gd4_spl}/Source/gd32f4xx_spi.c"
        "${gd4_spl}/Source/gd32f4xx_gpio.c"
        "${gd4_spl}/Source/gd32f4xx_rcu.c"
    LIBRARIES Nexus::IO Nexus::Arch
    INCLUDES "${gd4_soc}" "${gd4_soc}/private" "${NEXUS_SOURCE_DIR}/io/private"
)
target_link_options(
    gd32f4xx_spi_test
    PRIVATE
        -Wl,--wrap=spi_i2s_deinit,--wrap=spi_i2s_data_transmit,--wrap=spi_i2s_data_receive
)
nexus_google_test(
    gd32f4xx_spi_quad_test
    SOURCES
        "${CMAKE_CURRENT_LIST_DIR}/spi_quad_test.cpp"
        "${gd4_soc}/drivers/spi_quad/quad.c"
        "${gd4_soc}/../common/spi_quad/gd_quad_ops.c"
        "${gd4_spl}/Source/gd32f4xx_spi.c"
        "${gd4_spl}/Source/gd32f4xx_rcu.c"
    LIBRARIES Nexus::IO Nexus::Arch
    INCLUDES "${gd4_soc}/../common/spi_quad" "${gd4_soc}" "${gd4_soc}/private" "${NEXUS_SOURCE_DIR}/io/private"
)
target_link_options(
    gd32f4xx_spi_quad_test
    PRIVATE
        -Wl,--wrap=rcu_periph_reset_disable,--wrap=spi_i2s_data_transmit,--wrap=spi_i2s_data_receive
)
foreach(gd_i2c_test IN ITEMS gd32f4xx_i2c_test gd32f470_smbus_test)
    nexus_google_test(
        ${gd_i2c_test}
        SOURCES
            "${CMAKE_CURRENT_LIST_DIR}/i2c_test.cpp"
            "${NEXUS_SOURCE_DIR}/soc/gd32/common/i2c/master.c"
            "${gd4_soc}/drivers/i2c/pins.c"
            "${gd4_spl}/Source/gd32f4xx_i2c.c"
            "${gd4_spl}/Source/gd32f4xx_gpio.c"
            "${gd4_spl}/Source/gd32f4xx_rcu.c"
        LIBRARIES Nexus::IO Nexus::Arch
        INCLUDES "${gd4_soc}" "${gd4_soc}/private" "${NEXUS_SOURCE_DIR}/soc/gd32/common/i2c" "${NEXUS_SOURCE_DIR}/io/private"
    )
    target_link_options(
        ${gd_i2c_test}
        PRIVATE
            -Wl,--wrap=i2c_deinit,--wrap=i2c_start_on_bus,--wrap=i2c_stop_on_bus
            -Wl,--wrap=i2c_master_addressing,--wrap=i2c_flag_clear
            -Wl,--wrap=i2c_data_transmit,--wrap=i2c_data_receive
    )
endforeach()
target_link_libraries(gd32f470_smbus_test PRIVATE Nexus::SMBus)
target_include_directories(
    gd32f470_smbus_test
    PRIVATE "${gd4_soc}/../common/i2c/include"
)
target_compile_definitions(gd32f470_smbus_test PRIVATE NX_GD32_SMBUS_HOST=1)
include("${NEXUS_SOURCE_DIR}/cmake/platform/CMSISCore.cmake")
foreach(
    gd4_target
    IN
    ITEMS
        gd32f4xx_gpio_uart_test
        gd32f4xx_system_test
        gd32f4xx_spi_test
        gd32f4xx_spi_quad_test
        gd32f4xx_i2c_test
        gd32f470_smbus_test
)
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
    PRIVATE NX_GD32_GPIO_GATES=511 NX_GD32_UART_SELECTED=1
)
target_link_options(
    gd32f4xx_system_test
    PRIVATE -Wl,--wrap=timer_interrupt_flag_clear
)
# The unchanged 32-bit SPL uses unsigned-long masks on the LP64 native host.
set_property(
    SOURCE
        "${gd4_spl}/Source/gd32f4xx_i2c.c"
        "${gd4_spl}/Source/gd32f4xx_spi.c"
        "${gd4_spl}/Source/gd32f4xx_gpio.c"
        "${gd4_spl}/Source/gd32f4xx_usart.c"
        "${gd4_spl}/Source/gd32f4xx_rcu.c"
        "${gd4_spl}/Source/gd32f4xx_timer.c"
    APPEND
    PROPERTY COMPILE_OPTIONS -Wno-conversion
)

include("${CMAKE_CURRENT_LIST_DIR}/rtc/tests.cmake")

# The two independent publishers borrow the same finite descriptor through TC.
set(nexus_behavior_domain "soc;gd32f4xx;uart;dma")
nexus_google_test(
    gd32f4xx_uart_dma_test
    SOURCES
        "${CMAKE_CURRENT_LIST_DIR}/uart_dma_test.cpp"
        "${gd4_soc}/../common/uart/uart.c"
        "${gd4_soc}/drivers/uart/dma_tx.c"
        "${gd4_spl}/Source/gd32f4xx_dma.c"
        "${gd4_spl}/Source/gd32f4xx_rcu.c"
        "${gd4_spl}/Source/gd32f4xx_usart.c"
    LIBRARIES Nexus::IO Nexus::IODMA Nexus::Arch
    INCLUDES "${gd4_soc}/private" "${NEXUS_SOURCE_DIR}/io/private"
)
nexus_use_cmsis_core(gd32f4xx_uart_dma_test)
target_compile_definitions(gd32f4xx_uart_dma_test PRIVATE GD32F470)
target_compile_options(
    gd32f4xx_uart_dma_test
    PRIVATE "-include${gd4_models}/system_model.h"
)
target_include_directories(
    gd32f4xx_uart_dma_test
    SYSTEM
    PRIVATE "${gd4_sdk}/CMSIS/GD/GD32F4xx/Include" "${gd4_spl}/Include"
)
set_property(
    SOURCE "${gd4_spl}/Source/gd32f4xx_dma.c"
    APPEND
    PROPERTY COMPILE_OPTIONS -Wno-conversion
)

include("${CMAKE_CURRENT_LIST_DIR}/entropy/tests.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/ipa/tests.cmake")

include("${CMAKE_CURRENT_LIST_DIR}/adc/tests.cmake")

nexus_google_test(
    gd32f470_pll240_test
    SOURCES
        "${CMAKE_CURRENT_LIST_DIR}/clock/clock_test.cpp"
        "${gd4_soc}/system/system.c"
        "${gd4_soc}/system/pll240.c"
        "${gd4_spl}/Source/gd32f4xx_rcu.c"
        "${gd4_spl}/Source/gd32f4xx_timer.c"
    LIBRARIES Nexus::IO Nexus::Arch
    INCLUDES "${gd4_soc}/private"
)
nexus_use_cmsis_core(gd32f470_pll240_test)
target_include_directories(
    gd32f470_pll240_test
    SYSTEM
    PRIVATE "${gd4_sdk}/CMSIS/GD/GD32F4xx/Include" "${gd4_spl}/Include"
)
target_compile_definitions(
    gd32f470_pll240_test
    PRIVATE
        GD32F470
        NX_GD32_PLL240=1
        NX_GD32_GPIO_GATES=8
        NX_GD32_UART_SELECTED=0
)
target_compile_options(
    gd32f470_pll240_test
    PRIVATE
        -ffunction-sections
        -fdata-sections
        "-include${gd4_models}/system_model.h"
        "$<$<COMPILE_LANGUAGE:C>:-Wno-int-to-pointer-cast>"
)
target_link_options(gd32f470_pll240_test PRIVATE -Wl,--gc-sections)

include("${CMAKE_CURRENT_LIST_DIR}/iref/tests.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/dac/tests.cmake")
nexus_google_test(
    gd32f470_shallow_sleep_test
    SOURCES
        "${CMAKE_CURRENT_LIST_DIR}/sleep/sleep_test.cpp"
        "${gd4_soc}/system/sleep.c"
        "${NEXUS_SOURCE_DIR}/arch/arm/cortex_m/nx_arch_sleep.c"
    LIBRARIES Nexus::ClockDomain Nexus::IO Nexus::Arch
    INCLUDES
        "${gd4_soc}/include"
        "${gd4_soc}/private"
        "${NEXUS_SOURCE_DIR}/components/runtime/clock_domain/private"
        "${NEXUS_SOURCE_DIR}/tests/behavior/arch/arm/cortex_m"
)
nexus_use_cmsis_core(gd32f470_shallow_sleep_test)
target_compile_definitions(
    gd32f470_shallow_sleep_test
    PRIVATE GD32F470 NEXUS_ARCH_SLEEP_MODEL
)
target_include_directories(
    gd32f470_shallow_sleep_test
    SYSTEM
    PRIVATE "${gd4_sdk}/CMSIS/GD/GD32F4xx/Include" "${gd4_spl}/Include"
)

include("${CMAKE_CURRENT_LIST_DIR}/ethernet/tests.cmake")

nexus_google_test(
    gd32f470_stop_test
    SOURCES
        "${CMAKE_CURRENT_LIST_DIR}/stop/stop_test.cpp"
        "${gd4_soc}/system/stop.c"
    LIBRARIES Nexus::ClockDomain Nexus::Platform Nexus::IO Nexus::Arch
    INCLUDES "${gd4_soc}/include" "${gd4_soc}/private"
)
nexus_use_cmsis_core(gd32f470_stop_test)
target_compile_definitions(gd32f470_stop_test PRIVATE GD32F470)
target_compile_options(
    gd32f470_stop_test
    PRIVATE
        "-include${CMAKE_CURRENT_LIST_DIR}/stop/model.h"
        "$<$<COMPILE_LANGUAGE:C>:-Wno-int-to-pointer-cast>"
)
target_include_directories(
    gd32f470_stop_test
    SYSTEM
    PRIVATE "${gd4_sdk}/CMSIS/GD/GD32F4xx/Include" "${gd4_spl}/Include"
)

nexus_google_test(
    gd32f470_ctc_test
    SOURCES "${CMAKE_CURRENT_LIST_DIR}/ctc/ctc_test.cpp" "${gd4_soc}/system/ctc.c"
    LIBRARIES Nexus::IO Nexus::Arch Nexus::Core
    INCLUDES "${gd4_soc}/private" "${gd4_soc}/include"
)
nexus_use_cmsis_core(gd32f470_ctc_test)
target_compile_definitions(gd32f470_ctc_test PRIVATE GD32F470)
target_compile_options(
    gd32f470_ctc_test
    PRIVATE "$<$<COMPILE_LANGUAGE:C>:-Wno-int-to-pointer-cast>"
)
target_include_directories(
    gd32f470_ctc_test
    SYSTEM
    PRIVATE "${gd4_sdk}/CMSIS/GD/GD32F4xx/Include" "${gd4_spl}/Include"
)

include("${CMAKE_CURRENT_LIST_DIR}/sdio/tests.cmake")

include("${CMAKE_CURRENT_LIST_DIR}/exmc/tests.cmake")

nexus_google_test(
    gd32f4xx_exti_test
    SOURCES "${CMAKE_CURRENT_LIST_DIR}/exti/exti_test.cpp" "${gd4_soc}/drivers/exti/exti.c"
        "${gd4_soc}/../common/exti/gd_exti_ops.c"
    LIBRARIES Nexus::IO Nexus::Arch Nexus::Core
    INCLUDES "${gd4_soc}/../common/exti" "${gd4_soc}" "${gd4_soc}/private" "${gd4_models}" "${NEXUS_SOURCE_DIR}/io/private"
)
nexus_use_cmsis_core(gd32f4xx_exti_test)
target_compile_definitions(gd32f4xx_exti_test PRIVATE GD32F470)
target_compile_options(
    gd32f4xx_exti_test
    PRIVATE
        "-include${CMAKE_CURRENT_LIST_DIR}/exti/model.h"
        "$<$<COMPILE_LANGUAGE:C>:-Wno-int-to-pointer-cast>"
)
target_include_directories(
    gd32f4xx_exti_test
    SYSTEM
    PRIVATE "${gd4_sdk}/CMSIS/GD/GD32F4xx/Include" "${gd4_spl}/Include"
)

include("${CMAKE_CURRENT_LIST_DIR}/advanced_pwm/tests.cmake")

include("${CMAKE_CURRENT_LIST_DIR}/flash/tests.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/timer_inputs/tests.cmake")

include("${CMAKE_CURRENT_LIST_DIR}/pwm_group/tests.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/sdram/tests.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/nand/tests.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/sqpi/tests.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/sdio_function/tests.cmake")

target_link_options(
    gd32f470_smbus_test
    PRIVATE -Wl,--wrap=nx_gd32_smbus_alert_low
)
include("${CMAKE_CURRENT_LIST_DIR}/pccard/tests.cmake")
