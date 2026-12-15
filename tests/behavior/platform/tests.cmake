# Compile the production coordinator as C11 for injected owner plans.
add_library(
    nexus_platform_lifecycle_model
    STATIC
    "${nexus_google_root}/platform/platform_model.c"
)
target_include_directories(
    nexus_platform_lifecycle_model
    PUBLIC
        "${NEXUS_SOURCE_DIR}/platform/include"
        "${NEXUS_SOURCE_DIR}/platform/private"
        "${nexus_google_root}/platform"
)
target_link_libraries(
    nexus_platform_lifecycle_model
    PUBLIC Nexus::CoreTypes
    PRIVATE nexus_build_options nexus_owned_warnings
)
nexus_google_test(nexus_platform_lifecycle_test
    SOURCES "${nexus_google_root}/platform/platform_lifecycle_test.cpp"
    LIBRARIES nexus_platform_lifecycle_model
)

# Inject faults at the two hardware owners in the actual robot assembly.
set(robot_source "${NEXUS_SOURCE_DIR}/tests/integration/robot")
set(robot_bundle "${CMAKE_CURRENT_BINARY_DIR}/robot-lifecycle")
execute_process(
    COMMAND
        "${Python3_EXECUTABLE}" -B
        "${NEXUS_SOURCE_DIR}/tools/configure/configure.py" --test-support
        --source-root "${NEXUS_SOURCE_DIR}" --assembly
        "${robot_source}/native.toml" --output "${robot_bundle}"
    COMMAND_ERROR_IS_FATAL ANY
    OUTPUT_QUIET
)
nexus_google_configuration_inputs("${robot_bundle}")
set_property(
    SOURCE "${robot_bundle}/bindings.c"
    APPEND
    PROPERTY
        COMPILE_DEFINITIONS
            nx_native_gpio_stop_instance=nx_robot_gpio_stop
            nx_native_uart_configure_instance=nx_robot_uart_configure
)
foreach(entry run uart_only)
    set_source_files_properties(
        "${robot_source}/${entry}.c"
        PROPERTIES COMPILE_DEFINITIONS "main=nx_robot_${entry}"
    )
endforeach()
nexus_google_test(nexus_robot_lifecycle_test
    SOURCES "${nexus_google_root}/platform/robot_lifecycle_test.cpp"
        "${robot_source}/node.c" "${robot_source}/chassis.c"
        "${robot_source}/run.c" "${robot_source}/uart_only.c" "${robot_bundle}/bindings.c"
    LIBRARIES Nexus::NativeModel Nexus::Arch
    INCLUDES "${robot_bundle}" "${robot_source}" "${NEXUS_SOURCE_DIR}/tests/support/native/drivers"
)

# Register the production source once for models that must compile it with
# their own CPU macros. Cold declarations belong only to this unit and its test.
set(clock_source "${NEXUS_SOURCE_DIR}/platform/clock_domain/src/clock_domain.c")
add_library(nexus_clock_domain_model INTERFACE)
target_sources(nexus_clock_domain_model INTERFACE "${clock_source}")
target_include_directories(
    nexus_clock_domain_model
    INTERFACE "${NEXUS_SOURCE_DIR}/platform/clock_domain/include"
)
set_property(
    SOURCE "${clock_source}"
    APPEND
    PROPERTY
        INCLUDE_DIRECTORIES
            "$<TARGET_PROPERTY:nexus_clock_domain_lifecycle,INTERFACE_INCLUDE_DIRECTORIES>"
            "$<TARGET_PROPERTY:nexus_clock_domain_guard,INTERFACE_INCLUDE_DIRECTORIES>"
)

add_library(nexus_clock_domain_test_provider STATIC)
target_include_directories(
    nexus_clock_domain_test_provider
    PUBLIC "${NEXUS_SOURCE_DIR}/platform/clock_domain/include"
)
target_link_libraries(
    nexus_clock_domain_test_provider
    PUBLIC Nexus::Core
    PRIVATE
        nexus_clock_domain_model
        Nexus::Arch
        nexus_build_options
        nexus_owned_warnings
)
target_compile_definitions(
    nexus_clock_domain_test_provider
    PRIVATE
        nx_arch_is_privileged=nx_clock_test_privileged
        nx_arch_exception_number=nx_clock_test_exception
)
nexus_google_test(nexus_clock_domain_test SOURCES "${nexus_google_root}/platform/clock_domain_test.cpp"
    LIBRARIES nexus_clock_domain_test_provider nexus_clock_domain_lifecycle Nexus::Arch
)
foreach(sleep_family stm32f4)
    set(sleep_target "nexus_${sleep_family}_clock_sleep_test")
    nexus_google_test(${sleep_target} SOURCES "${nexus_google_root}/soc/stm32/stm32f4/system/clock_sleep_soc_test.cpp"
        "${NEXUS_SOC_SOURCE_${sleep_family}}/system/sleep.c"
        "${NEXUS_SOURCE_DIR}/arch/arm/cortex_m/nx_arch_sleep.c"
        LIBRARIES nexus_clock_domain_test_provider nexus_clock_domain_guard Nexus::Arch
        INCLUDES "${NEXUS_SOC_SOURCE_${sleep_family}}"
            "${nexus_google_root}/arch/arm/cortex_m"
            "${nexus_google_root}/soc/stm32/stm32f4/system"
    )
    target_compile_definitions(
        ${sleep_target}
        PRIVATE NEXUS_ARCH_SLEEP_MODEL STM32F407xx
    )
    target_compile_options(
        ${sleep_target}
        PRIVATE
            "$<$<COMPILE_LANGUAGE:C>:-include${nexus_google_root}/soc/stm32/stm32f4/system/clock_sleep_soc_model.h>"
    )
    target_include_directories(
        ${sleep_target}
        SYSTEM
        PRIVATE
            "${NEXUS_SOURCE_DIR}/vendors/st/cmsis_device_f4/Include"
            "${NEXUS_CMSIS_CORE_INCLUDE_DIR}"
    )
    nexus_use_cmsis_core(${sleep_target})
endforeach()
