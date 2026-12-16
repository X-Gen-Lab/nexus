# GD32F403 Quad-SPI phases and GPIO ownership against external register storage.
set(gd403_gpio_package "${NEXUS_SOURCE_DIR}/soc/gd32/gd32f403")
set(gd403_gpio_sdk "${NEXUS_SOURCE_DIR}/vendors/gigadevice/gd32f403/Firmware")
set(gd403_gpio_spl "${gd403_gpio_sdk}/GD32F403_standard_peripheral")
nexus_google_test(nexus_gd32f403_spi_quad_test
    SOURCES "${CMAKE_CURRENT_LIST_DIR}/spi_quad_test.cpp"
        "${gd403_gpio_package}/drivers/spi_quad/quad.c"
        "${gd403_gpio_package}/../common/spi_quad/gd_quad_ops.c"
        "${gd403_gpio_package}/gpio.c"
        "${gd403_gpio_spl}/Source/gd32f403_spi.c"
        "${gd403_gpio_spl}/Source/gd32f403_gpio.c"
        "${gd403_gpio_spl}/Source/gd32f403_rcu.c"
    LIBRARIES Nexus::IOSPITransaction Nexus::CoreTime Nexus::Arch
    INCLUDES "${gd403_gpio_package}/../common/spi_quad" "${NEXUS_SOURCE_DIR}/io/private" "${gd403_gpio_package}"
)
target_include_directories(
    nexus_gd32f403_spi_quad_test
    SYSTEM
    PRIVATE
        "${gd403_gpio_sdk}/CMSIS/GD/GD32F403/Include"
        "${gd403_gpio_spl}/Include"
)
include("${NEXUS_SOURCE_DIR}/cmake/platform/CMSISCore.cmake")
nexus_use_cmsis_core(nexus_gd32f403_spi_quad_test)
target_compile_definitions(
    nexus_gd32f403_spi_quad_test
    PRIVATE GD32F403 NX_GD403_GPIO_PORT_MASK=5U
)
set_property(
    SOURCE
        "${gd403_gpio_spl}/Source/gd32f403_gpio.c"
        "${gd403_gpio_spl}/Source/gd32f403_rcu.c"
        "${gd403_gpio_spl}/Source/gd32f403_spi.c"
    APPEND
    PROPERTY COMPILE_OPTIONS -Wno-conversion
)
target_link_options(
    nexus_gd32f403_spi_quad_test
    PRIVATE
        "-Wl,--wrap=rcu_periph_reset_disable,--wrap=spi_i2s_data_transmit,--wrap=spi_i2s_data_receive"
)
