include("${NEXUS_SOURCE_DIR}/cmake/platform/ControllerModes.cmake")
set(gd_private "${gd_engine}/private")
set(gd_vendor_includes
    "${gd_sdk}/CMSIS/GD/GD32F4xx/Include"
    "${gd_sdk}/GD32F4xx_standard_peripheral/Include"
)
set(gd_vendor_sources
    "${gd_sdk}/GD32F4xx_standard_peripheral/Source/gd32f4xx_rcu.c"
    "${gd_sdk}/GD32F4xx_standard_peripheral/Source/gd32f4xx_timer.c"
)
set(gd_sources ${gd_identity})
nexus_controller_names(gd_gpio_ports gpio)
set(gd_gpio_a 0)
set(gd_gpio_d 0)
if("GPIOA" IN_LIST gd_gpio_ports)
    set(gd_gpio_a 1)
endif()
if("GPIOD" IN_LIST gd_gpio_ports)
    set(gd_gpio_d 1)
endif()
set(gd_uart_selected 0)
if("gpio" IN_LIST NEXUS_SELECTED_KINDS)
    list(APPEND gd_sources "${gd_engine}/drivers/gpio/gpio.c")
endif()
if("uart" IN_LIST NEXUS_SELECTED_KINDS)
    set(gd_uart_selected 1)
    list(APPEND gd_sources "${gd_engine}/drivers/uart/uart.c")
    list(
        APPEND gd_vendor_sources
        "${gd_sdk}/GD32F4xx_standard_peripheral/Source/gd32f4xx_usart.c"
    )
endif()
if("crc" IN_LIST NEXUS_SELECTED_KINDS)
    set(gd_crc "${NEXUS_SOURCE_DIR}/soc/gd32/common/crc")
    list(APPEND gd_sources "${gd_crc}/crc.c")
    list(
        APPEND gd_vendor_sources
        "${gd_sdk}/GD32F4xx_standard_peripheral/Source/gd32f4xx_crc.c"
    )
endif()
if(gd_gpio_ports OR gd_uart_selected)
    list(
        APPEND gd_vendor_sources
        "${gd_sdk}/GD32F4xx_standard_peripheral/Source/gd32f4xx_gpio.c"
    )
endif()
add_library(${gd_target}_spl STATIC ${gd_vendor_sources})
target_link_libraries(${gd_target}_spl PRIVATE nexus_build_options)
target_include_directories(${gd_target}_spl PRIVATE "${gd_private}")
target_include_directories(
    ${gd_target}_spl
    SYSTEM
    PRIVATE ${gd_vendor_includes}
)
target_compile_definitions(${gd_target}_spl PRIVATE ${gd_define})
nexus_use_cmsis_core(${gd_target}_spl)
if(gd_sources)
    add_library(${gd_target} STATIC ${gd_sources})
    target_link_libraries(
        ${gd_target}
        PUBLIC Nexus::IO Nexus::Arch
        PRIVATE ${gd_target}_spl nexus_build_options nexus_owned_warnings
    )
    target_include_directories(${gd_target} PRIVATE "${gd_private}")
    if(gd_identity)
        target_include_directories(
            ${gd_target}
            PRIVATE "${NEXUS_SOURCE_DIR}/io/private"
        )
        target_compile_definitions(
            ${gd_target}
            PRIVATE NX_GD32_UID_ADDRESS=0x1FFF7A10U
        )
    endif()
    target_include_directories(
        ${gd_target}
        SYSTEM
        PRIVATE ${gd_vendor_includes}
    )
    target_compile_definitions(${gd_target} PRIVATE ${gd_define})
    nexus_use_cmsis_core(${gd_target})
else()
    add_library(${gd_target} INTERFACE)
    target_link_libraries(
        ${gd_target}
        INTERFACE Nexus::IO Nexus::Arch ${gd_target}_spl
    )
endif()
add_library(${gd_target}_startup_usage INTERFACE)
target_include_directories(${gd_target}_startup_usage INTERFACE "${gd_private}")
target_include_directories(
    ${gd_target}_startup_usage
    SYSTEM
    INTERFACE ${gd_vendor_includes}
)
if("crc" IN_LIST NEXUS_SELECTED_KINDS)
    target_include_directories(
        ${gd_target}
        PRIVATE "${gd_crc}" "${NEXUS_SOURCE_DIR}/io/private"
    )
    target_include_directories(${gd_target}_startup_usage INTERFACE "${gd_crc}")
endif()
nexus_use_cmsis_core(${gd_target}_startup_usage)
target_compile_definitions(
    ${gd_target}_startup_usage
    INTERFACE
        ${gd_define}
        "NX_GD32_GPIOA_SELECTED=${gd_gpio_a}"
        "NX_GD32_GPIOD_SELECTED=${gd_gpio_d}"
        "NX_GD32_UART_SELECTED=${gd_uart_selected}"
)
set_target_properties(
    ${gd_target}
    PROPERTIES
        NEXUS_STARTUP_USAGE_TARGET ${gd_target}_startup_usage
        NEXUS_STARTUP_SOURCES "${gd_startup};${gd_engine}/system/system.c"
)
