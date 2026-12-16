# Public factory callbacks compose a real UART and DE GPIO, without a new HAL.
set(qiming_rs485_bundle "${CMAKE_CURRENT_BINARY_DIR}/qiming-rs485-factory")
execute_process(
    COMMAND
        "${Python3_EXECUTABLE}" -B
        "${NEXUS_SOURCE_DIR}/tools/configure/configure.py" --test-support
        --source-root "${NEXUS_SOURCE_DIR}" --assembly
        "${NEXUS_SOURCE_DIR}/boards/stm32f407zg_qiming_v41/assemblies/rs485-transport.toml"
        --output "${qiming_rs485_bundle}"
    RESULT_VARIABLE qiming_rs485_generated
    OUTPUT_VARIABLE qiming_rs485_output
    ERROR_VARIABLE qiming_rs485_error
)
if(NOT qiming_rs485_generated EQUAL 0)
    message(
        FATAL_ERROR
        "RS485 factory rejected: ${qiming_rs485_output}${qiming_rs485_error}"
    )
endif()
nexus_google_configuration_inputs("${qiming_rs485_bundle}")
nexus_google_test(nexus_qiming_rs485_factory_test STM32F4_LL
    SOURCES "${nexus_google_root}/soc/stm32/stm32f4/uart/qiming_rs485_factory_test.cpp" "${qiming_rs485_bundle}/bindings.c"
        "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4/drivers/uart/uart.c"
        "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4/drivers/uart/uart_hardware.c"
        "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4/drivers/uart/uart_cold.c"
        "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4/drivers/gpio/gpio.c"
        "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4/system/platform_cold.c"
        "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4/system/platform_lifecycle.c"
        "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4/system/platform_coordinator.c"
        "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4/system/system_lifecycle.c"
    LIBRARIES Nexus::IOUARTRS485
    INCLUDES "${qiming_rs485_bundle}"
        "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4"
        "${NEXUS_SOURCE_DIR}/arch/include"
        "${NEXUS_SOURCE_DIR}/tests/support/arm/stm32f4"
)
target_include_directories(
    nexus_qiming_rs485_factory_test
    SYSTEM
    PRIVATE "${NEXUS_SOURCE_DIR}/vendors/st/cmsis_device_f4/Include"
)
target_compile_definitions(
    nexus_qiming_rs485_factory_test
    PRIVATE
        STM32F407xx
        _init=nx_qiming_rs485_fixture_init
        _fini=nx_qiming_rs485_fixture_fini
)
target_compile_options(
    nexus_qiming_rs485_factory_test
    PRIVATE
        "-include${nexus_google_root}/soc/stm32/stm32f4/uart/qiming_rs485_factory_model.h"
)
