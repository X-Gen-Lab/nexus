# Compile real provider sources against deterministic register/event models.
include("${NEXUS_SOURCE_DIR}/tests/cmake/CMSISHostModel.cmake")
set(stm32_root "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4")
set(stm32_device "${NEXUS_SOURCE_DIR}/vendors/st/cmsis_device_f4/Include")
nexus_cmsis_core_include(stm32_cmsis)
add_executable(
    contract_stm32_system_model
    "${stm32_root}/system/clock.c"
    "${stm32_root}/system/identity.c"
    "${stm32_root}/system/startup.c"
    "../stm32_system_test.c"
)
add_executable(
    contract_stm32_io_model
    "${stm32_root}/system/reset.c"
    "${stm32_root}/drivers/gpio/gpio.c"
    "${stm32_root}/drivers/uart/uart.c"
    "${stm32_root}/drivers/spi/spi.c"
    "${stm32_root}/drivers/i2c/i2c.c"
    "${stm32_root}/drivers/i2c/i2c_cold.c"
    "${stm32_root}/drivers/flash/flash.c"
    "${stm32_root}/drivers/watchdog/watchdog.c"
    "${stm32_root}/drivers/exti/exti.c"
    "${stm32_root}/drivers/timer/timer.c"
    "${stm32_root}/drivers/adc/adc.c"
    "../stm32_io_test.c"
)
execute_process(
    COMMAND
        "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/generate_constructors.py"
        "${NEXUS_SOURCE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/stm32_constructors.h"
    COMMAND_ERROR_IS_FATAL ANY
)
# Register the actual common generator and sealed fact inputs used above.
file(
    READ "${CMAKE_CURRENT_BINARY_DIR}/stm32_constructors.inputs.json"
    constructor_inputs
)
string(JSON constructor_count LENGTH "${constructor_inputs}")
math(EXPR constructor_last "${constructor_count} - 1")
foreach(index RANGE 0 ${constructor_last})
    string(JSON input GET "${constructor_inputs}" ${index})
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${input}")
endforeach()
add_executable(
    contract_stm32_constructor_model
    "${stm32_root}/drivers/gpio/gpio.c"
    "${stm32_root}/drivers/exti/exti.c"
    "${stm32_root}/drivers/timer/timer.c"
    "${stm32_root}/drivers/spi/spi.c"
    "${stm32_root}/drivers/i2c/i2c.c"
    "${stm32_root}/drivers/i2c/i2c_cold.c"
    "../stm32_constructor_test.c"
)
target_include_directories(
    contract_stm32_constructor_model
    PRIVATE "${CMAKE_CURRENT_BINARY_DIR}" "${NEXUS_SOURCE_DIR}/platform/include"
)
foreach(
    target
    contract_stm32_system_model
    contract_stm32_io_model
    contract_stm32_constructor_model
)
    include("${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4/sdk/STM32Official.cmake")
    nexus_stm32f4_official(${target})
    target_compile_options(
        ${target}
        PRIVATE
            "-include${NEXUS_SOURCE_DIR}/tests/behavior/soc/stm32/stm32f4/shared/stm32_official_model.h"
    )
    target_include_directories(
        ${target}
        PRIVATE
            "${stm32_root}"
            "${stm32_root}/../common/i2c_v1_async"
            "${NEXUS_SOURCE_DIR}/io/private"
            "${NEXUS_SOURCE_DIR}/arch/include"
    )
    target_include_directories(
        ${target}
        SYSTEM
        PRIVATE "${stm32_device}" "${stm32_cmsis}"
    )
    nexus_use_cmsis_core(${target})
    nexus_use_cmsis_host_model(${target})
    target_compile_definitions(${target} PRIVATE NEXUS_STM32_MODEL STM32F407xx)
    target_link_libraries(
        ${target}
        PRIVATE Nexus::IOContract nexus_build_options nexus_owned_warnings
    )
    target_compile_options(${target} PRIVATE -UNDEBUG)
    add_test(NAME ${target} COMMAND ${target})
    set_tests_properties(
        ${target}
        PROPERTIES TIMEOUT 30 LABELS "host;integration;stm32f4;model"
    )
endforeach()
target_link_libraries(contract_stm32_system_model PRIVATE Nexus::CoreFault)
target_link_libraries(
    contract_stm32_io_model
    PRIVATE
        Nexus::CoreTime
        Nexus::IOADC
        Nexus::IOEXTI
        Nexus::IOFlash
        Nexus::IOGPIO
        Nexus::IOI2C
        Nexus::IOTimer
        Nexus::IOSPI
        Nexus::IOUART
        Nexus::IOWake
        Nexus::IOWatchdog
)
target_link_libraries(
    contract_stm32_constructor_model
    PRIVATE Nexus::CoreTime Nexus::IOI2C Nexus::IOTimer Nexus::IOWake
)
target_compile_options(
    contract_stm32_system_model
    PRIVATE "-include${CMAKE_CURRENT_SOURCE_DIR}/model_poll.h"
)
target_compile_definitions(
    contract_stm32_io_model
    PRIVATE NX_STM32_GPIO_LATCH_MODEL
)
target_compile_options(
    contract_stm32_io_model
    PRIVATE "-include${CMAKE_CURRENT_SOURCE_DIR}/io_poll.h"
)
target_compile_definitions(contract_stm32_constructor_model PRIVATE _GNU_SOURCE)
target_compile_options(
    contract_stm32_constructor_model
    PRIVATE "-include${CMAKE_CURRENT_SOURCE_DIR}/constructor_model.h"
)
