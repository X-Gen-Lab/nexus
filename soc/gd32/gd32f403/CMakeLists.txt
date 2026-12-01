set(gd_root "${CMAKE_CURRENT_LIST_DIR}")
set(supplier "${NEXUS_SOURCE_DIR}/vendors/gigadevice/gd32f403")
set(firmware "${supplier}/Firmware")
set(spl "${firmware}/GD32F403_standard_peripheral")
if(NOT NEXUS_VENDOR_DEVICE_DEFINE STREQUAL "GD32F403")
    message(FATAL_ERROR "The F403 package requires the exact F403 SDK device")
endif()
add_library(nexus_gd403_usage INTERFACE)
target_include_directories(nexus_gd403_usage INTERFACE "${gd_root}")
target_include_directories(
    nexus_gd403_usage
    SYSTEM
    INTERFACE "${firmware}/CMSIS/GD/GD32F403/Include" "${spl}/Include"
)
target_compile_definitions(nexus_gd403_usage INTERFACE GD32F403)
nexus_use_cmsis_core(nexus_gd403_usage)
add_library(
    nexus_gd403_spl
    STATIC
    "${spl}/Source/gd32f403_rcu.c"
    "${spl}/Source/gd32f403_timer.c"
)
target_link_libraries(
    nexus_gd403_spl
    PRIVATE nexus_gd403_usage nexus_build_options
)
set(gd403_sources "${gd_root}/../common/identity/chip.c")
if("gpio" IN_LIST NEXUS_SELECTED_KINDS)
    target_sources(nexus_gd403_spl PRIVATE "${spl}/Source/gd32f403_gpio.c")
    list(APPEND gd403_sources gpio.c)
endif()
if("crc" IN_LIST NEXUS_SELECTED_KINDS)
    set(gd403_crc "${gd_root}/../common/crc")
    list(APPEND gd403_sources "${gd403_crc}/crc.c")
    target_sources(nexus_gd403_spl PRIVATE "${spl}/Source/gd32f403_crc.c")
    target_include_directories(nexus_gd403_usage INTERFACE "${gd403_crc}")
endif()
add_library(nexus_soc_gd32f403 STATIC ${gd403_sources})
target_compile_definitions(
    nexus_soc_gd32f403
    PRIVATE NX_GD32_UID_ADDRESS=0x1FFFF7E8U
)
target_include_directories(
    nexus_soc_gd32f403
    PRIVATE "${NEXUS_SOURCE_DIR}/io/private"
)
target_link_libraries(
    nexus_soc_gd32f403
    PUBLIC Nexus::IO Nexus::Arch
    PRIVATE
        nexus_gd403_usage
        nexus_gd403_spl
        nexus_build_options
        nexus_owned_warnings
)
set_target_properties(
    nexus_soc_gd32f403
    PROPERTIES
        NEXUS_STARTUP_USAGE_TARGET nexus_gd403_usage
        NEXUS_STARTUP_SOURCES
            "${supplier}/${NEXUS_VENDOR_DEVICE_STARTUP};${gd_root}/system.c"
)
