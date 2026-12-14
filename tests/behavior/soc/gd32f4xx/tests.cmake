# Run the production GPIO, USART0 and TIMER1 paths with real GD32F4xx SPL.
# Keep each leaf's domain local while retaining the directory's source properties.
function(nexus_gd4_suite group)
    set(nexus_behavior_domain "soc;gd32f4xx;${group}")
    include("${CMAKE_CURRENT_FUNCTION_LIST_DIR}/${group}/tests.cmake")
endfunction()

nexus_gd4_suite(spi_dma)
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
    LIBRARIES Nexus::CoreTime Nexus::IOGPIO Nexus::IOUART Nexus::Arch
    INCLUDES "${gd4_soc}/private"
)
target_link_options(
    gd32f4xx_gpio_uart_test
    PRIVATE -Wl,--wrap=gpio_output_options_set
)
target_compile_definitions(gd32f4xx_gpio_uart_test PRIVATE NX_GD32_USART0_LIN=1)
nexus_google_test(
    gd32f4xx_system_test
    SOURCES
        "${gd4_models}/system_test.cpp"
        "${CMAKE_CURRENT_LIST_DIR}/reset_test.cpp"
        "${gd4_soc}/system/system.c"
        "${gd4_soc}/drivers/exmc/exmc.c"
        "${gd4_soc}/drivers/exti/exti.c"
        "${gd4_soc}/../common/exti/gd_exti_ops.c"
        "${gd4_spl}/Source/gd32f4xx_exmc.c"
        "${gd4_spl}/Source/gd32f4xx_gpio.c"
        "${gd4_spl}/Source/gd32f4xx_rcu.c"
        "${gd4_spl}/Source/gd32f4xx_timer.c"
    LIBRARIES Nexus::CoreFault Nexus::IOExternalBus Nexus::IOEXTI Nexus::Arch
    INCLUDES
        "${gd4_soc}"
        "${gd4_soc}/private"
        "${gd4_soc}/../common/exti"
        "${gd4_models}"
        "${NEXUS_SOURCE_DIR}/io/private"
)
nexus_google_test(
    gd32f4xx_spi_test
    SOURCES
        "${CMAKE_CURRENT_LIST_DIR}/spi_test.cpp"
        "${gd4_soc}/drivers/spi/spi.c"
        "${gd4_soc}/../common/spi_words/gd_spi_core_ops.c"
        "${gd4_spl}/Source/gd32f4xx_spi.c"
        "${gd4_spl}/Source/gd32f4xx_gpio.c"
        "${gd4_spl}/Source/gd32f4xx_rcu.c"
    LIBRARIES Nexus::IOSPI Nexus::CoreTime Nexus::Arch
    INCLUDES "${gd4_soc}/../common/spi_words" "${gd4_soc}" "${gd4_soc}/private" "${NEXUS_SOURCE_DIR}/io/private"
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
    LIBRARIES Nexus::IOSPITransaction Nexus::CoreTime Nexus::Arch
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
        LIBRARIES Nexus::CoreTime Nexus::IOI2C Nexus::Arch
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
foreach(
    gd_target_test
    IN
    ITEMS gd32f470_i2c_target_rx_test gd32f470_i2c_target_tx_test
)
    nexus_google_test(
        ${gd_target_test}
        SOURCES
            "${CMAKE_CURRENT_LIST_DIR}/i2c_target_test.cpp"
            "${gd4_soc}/../common/i2c/master.c"
            "${gd4_soc}/drivers/i2c/pins.c"
            "${gd4_soc}/drivers/i2c/target.c"
            "${gd4_spl}/Source/gd32f4xx_i2c.c"
            "${gd4_spl}/Source/gd32f4xx_gpio.c"
            "${gd4_spl}/Source/gd32f4xx_rcu.c"
        LIBRARIES Nexus::CoreTime Nexus::IOI2C Nexus::IOI2CTarget Nexus::Arch
        INCLUDES "${gd4_soc}" "${gd4_soc}/private" "${gd4_soc}/../common/i2c" "${NEXUS_SOURCE_DIR}/io/private"
    )
    target_compile_options(
        ${gd_target_test}
        PRIVATE
            "-include${gd4_models}/system_model.h"
            "-include${CMAKE_CURRENT_LIST_DIR}/i2c_target_model.h"
    )
    target_link_options(
        ${gd_target_test}
        PRIVATE
            -Wl,--wrap=i2c_deinit,--wrap=i2c_ack_config
            -Wl,--wrap=i2c_data_transmit,--wrap=i2c_data_receive
    )
endforeach()
target_compile_definitions(
    gd32f470_i2c_target_tx_test
    PRIVATE NX_GD32_I2C_TARGET_TX=1
)
target_link_libraries(gd32f4xx_i2c_test PRIVATE Nexus::AT24C02)
target_link_libraries(gd32f470_smbus_test PRIVATE Nexus::SMBusTransaction)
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
        gd32f470_i2c_target_rx_test
        gd32f470_i2c_target_tx_test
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
nexus_gd32_scs(gd32f4xx_gpio_uart_test)
nexus_gd32_scs(gd32f4xx_system_test)
nexus_gd32_scs(gd32f4xx_spi_test)
nexus_gd32_scs(gd32f4xx_i2c_test)
nexus_gd32_scs(gd32f470_smbus_test)
target_compile_options(
    gd32f4xx_gpio_uart_test
    PRIVATE "-include${gd4_models}/model.h"
)
target_compile_options(
    gd32f4xx_system_test
    PRIVATE "-include${CMAKE_CURRENT_LIST_DIR}/exti/model.h"
)
target_compile_definitions(
    gd32f4xx_system_test
    PRIVATE
        NX_GD32_GPIO_GATES=511
        NX_GD32_UART_SELECTED=1
        NX_GD32_SHARED_SYSCFG=1
)
target_link_options(
    gd32f4xx_system_test
    PRIVATE -Wl,--wrap=timer_interrupt_flag_clear
)
# The unchanged 32-bit SPL uses unsigned-long masks on the LP64 native host.
set_property(
    SOURCE
        "${gd4_spl}/Source/gd32f4xx_exmc.c"
        "${gd4_spl}/Source/gd32f4xx_i2c.c"
        "${gd4_spl}/Source/gd32f4xx_spi.c"
        "${gd4_spl}/Source/gd32f4xx_gpio.c"
        "${gd4_spl}/Source/gd32f4xx_usart.c"
        "${gd4_spl}/Source/gd32f4xx_rcu.c"
        "${gd4_spl}/Source/gd32f4xx_timer.c"
    APPEND
    PROPERTY COMPILE_OPTIONS -Wno-conversion
)

nexus_gd4_suite(rtc)
nexus_gd4_suite(uart_rx_dma)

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
    LIBRARIES Nexus::CoreTime Nexus::IOUART Nexus::IODMA Nexus::Arch
    INCLUDES "${gd4_soc}/private" "${NEXUS_SOURCE_DIR}/io/private"
)
nexus_use_cmsis_core(gd32f4xx_uart_dma_test)
nexus_gd32_scs(gd32f4xx_uart_dma_test)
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

set(nexus_behavior_domain "soc;gd32f4xx")
nexus_gd4_suite(entropy)
nexus_gd4_suite(ipa)

nexus_gd4_suite(adc)
nexus_gd4_suite(adc_finite)

function(nexus_gd4_clock_contract target device profile)
    set(nexus_behavior_domain "soc;gd32f4xx;clock")
    nexus_google_test(
        ${target}
        SOURCES
            "${CMAKE_CURRENT_LIST_DIR}/clock/clock_test.cpp"
            "${gd4_soc}/system/system.c"
            "${gd4_soc}/system/pll_run.c"
            "${gd4_spl}/Source/gd32f4xx_rcu.c"
            "${gd4_spl}/Source/gd32f4xx_timer.c"
        LIBRARIES Nexus::CoreFault nexus_platform_lifecycle_model Nexus::IOContract Nexus::Arch
        INCLUDES "${gd4_soc}/private"
    )
    nexus_use_cmsis_core(${target})
    target_include_directories(
        ${target}
        SYSTEM
        PRIVATE "${gd4_sdk}/CMSIS/GD/GD32F4xx/Include" "${gd4_spl}/Include"
    )
    target_compile_definitions(
        ${target}
        PRIVATE
            ${device}
            ${profile}=1
            NX_GD32_GPIO_GATES=8
            NX_GD32_UART_SELECTED=0
    )
    target_compile_options(
        ${target}
        PRIVATE
            -ffunction-sections
            -fdata-sections
            "-include${gd4_models}/system_model.h"
            "$<$<COMPILE_LANGUAGE:C>:-Wno-int-to-pointer-cast>"
    )
    target_link_options(${target} PRIVATE -Wl,--gc-sections)
endfunction()
nexus_gd4_clock_contract(gd32f470_pll240_test GD32F470 NX_GD32_PLL240)
nexus_gd4_clock_contract(gd32f407_pll168_test GD32F407 NX_GD32_PLL168)

nexus_gd4_suite(iref)
nexus_gd4_suite(dac)
set(nexus_behavior_domain "soc;gd32f4xx;sleep")
nexus_google_test(
    gd32f470_shallow_sleep_test
    SOURCES
        "${CMAKE_CURRENT_LIST_DIR}/sleep/sleep_test.cpp"
        "${gd4_soc}/system/sleep.c"
        "${NEXUS_SOURCE_DIR}/arch/arm/cortex_m/nx_arch_sleep.c"
    LIBRARIES Nexus::ClockDomain nexus_clock_domain_guard Nexus::IOContract Nexus::Arch
    INCLUDES
        "${gd4_soc}/include"
        "${gd4_soc}/private"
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

nexus_gd4_suite(ethernet)

set(nexus_behavior_domain "soc;gd32f4xx;stop")
nexus_google_test(
    gd32f470_stop_test
    SOURCES
        "${CMAKE_CURRENT_LIST_DIR}/stop/stop_test.cpp"
        "${gd4_soc}/system/stop.c"
    LIBRARIES Nexus::ClockDomain Nexus::Platform Nexus::IOContract Nexus::Arch
    INCLUDES "${gd4_soc}/include" "${gd4_soc}/private"
)
nexus_use_cmsis_core(gd32f470_stop_test)
nexus_gd32_scs(gd32f470_stop_test)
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

nexus_gd4_suite(ctc)

nexus_gd4_suite(sdio)

nexus_gd4_suite(exmc)

set(nexus_behavior_domain "soc;gd32f4xx;exti")
nexus_google_test(
    gd32f4xx_exti_test
    SOURCES "${CMAKE_CURRENT_LIST_DIR}/exti/exti_test.cpp" "${gd4_soc}/drivers/exti/exti.c"
        "${gd4_soc}/../common/exti/gd_exti_ops.c"
    LIBRARIES Nexus::IOContract Nexus::Arch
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

nexus_gd4_suite(advanced_pwm)

nexus_gd4_suite(flash)
nexus_gd4_suite(timer_inputs)

nexus_gd4_suite(pwm_group)
nexus_gd4_suite(sdram)
nexus_gd4_suite(nand)
nexus_gd4_suite(sqpi)
nexus_gd4_suite(sdio_function)

target_link_options(
    gd32f470_smbus_test
    PRIVATE -Wl,--wrap=nx_gd32_smbus_alert_low
)
nexus_gd4_suite(pccard)

nexus_gd4_suite(lcd8080)
nexus_gd4_suite(usbfs)
nexus_gd4_suite(usbhs)
nexus_gd4_suite(usbhost)
nexus_gd4_suite(dci)
