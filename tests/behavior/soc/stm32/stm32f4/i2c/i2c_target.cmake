# Share production objects between two processes with independent MMIO state.
set(i2c_target_includes
    "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4"
    "${NEXUS_SOURCE_DIR}/io/include"
    "${NEXUS_SOURCE_DIR}/arch/include"
)
add_library(nexus_f407_i2c_target_model OBJECT)
nexus_google_sources(nexus_f407_i2c_target_model STM32F4_LL
    SOURCES "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4/drivers/i2c/i2c_target.c"
        "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4/drivers/gpio/gpio.c"
    LIBRARIES Nexus::CoreRequest
    INCLUDES ${i2c_target_includes}
)
nexus_google_test(nexus_stm32_i2c_target_cold_test STM32F4_LL
    SOURCES "${CMAKE_CURRENT_LIST_DIR}/i2c_target_cold_test.cpp"
    LIBRARIES Nexus::CoreRequest nexus_f407_i2c_target_model
    INCLUDES ${i2c_target_includes}
)
nexus_google_test(nexus_stm32_i2c_target_exchange_test STM32F4_LL
    SOURCES "${CMAKE_CURRENT_LIST_DIR}/i2c_target_exchange_test.cpp"
        "${CMAKE_CURRENT_LIST_DIR}/i2c_target_exchange_model.cpp"
        "${NEXUS_SOURCE_DIR}/io/src/api/i2c_target.c"
    LIBRARIES Nexus::CoreRequest nexus_f407_i2c_target_model
    INCLUDES ${i2c_target_includes}
)
foreach(
    unit
    nexus_f407_i2c_target_model
    nexus_stm32_i2c_target_cold_test
    nexus_stm32_i2c_target_exchange_test
)
    target_include_directories(
        ${unit}
        SYSTEM
        PRIVATE "${NEXUS_SOURCE_DIR}/vendors/st/cmsis_device_f4/Include"
    )
    nexus_use_cmsis_core(${unit})
    target_compile_definitions(
        ${unit}
        PRIVATE
            STM32F407xx
            NEXUS_CMSIS_HOST_MODEL=1
            nx_arch_is_privileged=nx_target_privileged
            nx_arch_in_isr=nx_target_in_isr
            nx_arch_irq_is_masked=nx_target_masked
            nx_arch_dsb=nx_target_dsb
    )
    target_compile_options(
        ${unit}
        PRIVATE "-include${CMAKE_CURRENT_LIST_DIR}/i2c_target_model.h"
    )
endforeach()

set(target_bundle "${CMAKE_CURRENT_BINARY_DIR}/f407-i2c-target-factory")
execute_process(
    COMMAND
        "${Python3_EXECUTABLE}" -B
        "${NEXUS_SOURCE_DIR}/tools/configure/configure.py" --test-support
        --source-root "${NEXUS_SOURCE_DIR}" --assembly
        "${NEXUS_SOURCE_DIR}/tests/integration/assemblies/i2c_target/ve-target.toml"
        --output "${target_bundle}"
    RESULT_VARIABLE target_generated
    OUTPUT_VARIABLE target_output
    ERROR_VARIABLE target_error
)
if(NOT target_generated EQUAL 0)
    message(
        FATAL_ERROR
        "I2C target factory rejected: ${target_output}${target_error}"
    )
endif()
foreach(navigation input_paths.json configuration_code_paths.json)
    file(READ "${target_bundle}/${navigation}" target_inputs)
    string(JSON count LENGTH "${target_inputs}")
    math(EXPR last "${count} - 1")
    foreach(index RANGE 0 ${last})
        string(JSON label MEMBER "${target_inputs}" ${index})
        string(JSON input GET "${target_inputs}" "${label}")
        set_property(
            DIRECTORY
            APPEND
            PROPERTY CMAKE_CONFIGURE_DEPENDS "${input}"
        )
    endforeach()
endforeach()
nexus_google_test(nexus_stm32_i2c_target_factory_test STM32F4_LL
    SOURCES "${nexus_google_root}/soc/stm32/stm32f4/i2c/i2c_target_factory_test.cpp" "${target_bundle}/bindings.c"
        "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4/drivers/i2c/i2c_target.c"
        "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4/system/platform_cold.c"
        "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4/system/platform_lifecycle.c"
        "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4/system/platform_coordinator.c"
        "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4/system/system_lifecycle.c"
        "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4/drivers/gpio/gpio.c"
    LIBRARIES Nexus::CoreRequest Nexus::IOI2CTarget
    INCLUDES "${target_bundle}"
        "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4"
        "${NEXUS_SOURCE_DIR}/tests/support/arm/stm32f4"
        "${NEXUS_SOURCE_DIR}/arch/include"
)
target_include_directories(
    nexus_stm32_i2c_target_factory_test
    SYSTEM
    PRIVATE "${NEXUS_SOURCE_DIR}/vendors/st/cmsis_device_f4/Include"
)
target_compile_definitions(
    nexus_stm32_i2c_target_factory_test
    PRIVATE
        STM32F407xx
        _init=nx_target_factory_init
        _fini=nx_target_factory_fini
)
target_compile_options(
    nexus_stm32_i2c_target_factory_test
    PRIVATE
        "-include${nexus_google_root}/soc/stm32/stm32f4/i2c/i2c_target_factory_model.h"
)
