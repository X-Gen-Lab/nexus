# Exercise the actual ESP-IDF providers against an isolated FIFO/pin model.
# Author: Nexus Team
nexus_google_test(
    nexus_esp_io_test
    SOURCES
        "${CMAKE_CURRENT_LIST_DIR}/peripherals_test.cpp"
        "${NEXUS_SOURCE_DIR}/soc/espressif/i2c.c"
        "${NEXUS_SOURCE_DIR}/soc/espressif/spi.c"
        "${NEXUS_SOURCE_DIR}/soc/espressif/pwm.c"
        "${NEXUS_SOURCE_DIR}/soc/espressif/timer.c"
        "${NEXUS_SOURCE_DIR}/soc/espressif/watchdog.c"
        "${NEXUS_SOURCE_DIR}/soc/espressif/exti.c"
        "${NEXUS_SOURCE_DIR}/io/src/api/i2c.c"
        "${NEXUS_SOURCE_DIR}/io/src/api/spi.c"
        "${NEXUS_SOURCE_DIR}/io/src/api/timer.c"
        "${NEXUS_SOURCE_DIR}/io/src/api/watchdog.c"
        "${NEXUS_SOURCE_DIR}/io/src/api/exti.c"
        "${CMAKE_CURRENT_LIST_DIR}/io_test.cpp"
        "${NEXUS_SOURCE_DIR}/soc/espressif/gpio.c"
        "${NEXUS_SOURCE_DIR}/soc/espressif/uart.c"
        "${NEXUS_SOURCE_DIR}/io/src/api/gpio.c"
        "${NEXUS_SOURCE_DIR}/io/src/api/uart.c"
        "${NEXUS_SOURCE_DIR}/core/src/request.c"
        "${NEXUS_SOURCE_DIR}/core/src/time.c"
    INCLUDES
        "${CMAKE_CURRENT_LIST_DIR}"
        "${NEXUS_SOURCE_DIR}/soc/espressif/include"
        "${NEXUS_SOURCE_DIR}/arch/include"
        "${NEXUS_SOURCE_DIR}/io/include"
        "${NEXUS_SOURCE_DIR}/io/private"
        "${NEXUS_SOURCE_DIR}/core/include"
)

target_compile_definitions(nexus_esp_io_test PRIVATE NX_ARCH_ESP_IDF=1)
