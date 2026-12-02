# The resolver verifies the selected upstream source import before this target.
set(gd_target nexus_soc_gd32f4xx)
set(gd_engine "${CMAKE_CURRENT_LIST_DIR}")
set(gd_supplier "${NEXUS_SOURCE_DIR}/vendors/gigadevice/gd32f4xx")
set(gd_sdk "${gd_supplier}/Firmware")
if(NOT NEXUS_VENDOR_DEVICE_DEFINE OR NOT NEXUS_VENDOR_DEVICE_STARTUP)
    message(
        FATAL_ERROR
        "Missing GD32 device catalogue compiler and startup selection"
    )
endif()
set(gd_define "${NEXUS_VENDOR_DEVICE_DEFINE}")
set(gd_startup "${gd_supplier}/${NEXUS_VENDOR_DEVICE_STARTUP}")
set(gd_identity "${NEXUS_SOURCE_DIR}/soc/gd32/common/identity/chip.c")
include("${gd_engine}/provider.cmake")
if("current_ref" IN_LIST NEXUS_SELECTED_KINDS)
    add_library(
        nexus_gd32_iref_trim
        STATIC
        EXCLUDE_FROM_ALL
        drivers/iref/iref_trim.c
    )
    target_include_directories(
        nexus_gd32_iref_trim
        PUBLIC "${gd_engine}/include"
        PRIVATE "${gd_private}" "${NEXUS_SOURCE_DIR}/io/private"
    )
    target_include_directories(
        nexus_gd32_iref_trim
        SYSTEM
        PRIVATE ${gd_vendor_includes}
    )
    target_compile_definitions(nexus_gd32_iref_trim PRIVATE ${gd_define})
    target_link_libraries(
        nexus_gd32_iref_trim
        PUBLIC Nexus::IO
        PRIVATE
            ${gd_target}
            Nexus::Arch
            nexus_build_options
            nexus_owned_warnings
    )
    nexus_use_cmsis_core(nexus_gd32_iref_trim)
    add_library(Nexus::GD32IrefTrim ALIAS nexus_gd32_iref_trim)
endif()

if(
    NEXUS_EXACT_PART STREQUAL "GD32F470ZGT6"
    AND NEXUS_BACKEND STREQUAL "baremetal"
)
    add_library(nexus_gd32f470_sleep STATIC EXCLUDE_FROM_ALL system/sleep.c)
    target_include_directories(
        nexus_gd32f470_sleep
        PUBLIC "${gd_engine}/include"
        PRIVATE
            "${gd_private}"
            "${NEXUS_SOURCE_DIR}/components/runtime/clock_domain/private"
    )
    target_include_directories(
        nexus_gd32f470_sleep
        SYSTEM
        PRIVATE ${gd_vendor_includes}
    )
    target_compile_definitions(nexus_gd32f470_sleep PRIVATE ${gd_define})
    target_link_libraries(
        nexus_gd32f470_sleep
        PUBLIC Nexus::ClockDomain
        PRIVATE Nexus::Arch Nexus::IO nexus_build_options nexus_owned_warnings
    )
    nexus_use_cmsis_core(nexus_gd32f470_sleep)
    add_library(Nexus::GD32F470Sleep ALIAS nexus_gd32f470_sleep)
endif()

if("stop_wakeup=key-up-pa0" IN_LIST NEXUS_SELECTED_BOARD_HARDWARE)
    if(
        NOT NEXUS_EXACT_PART STREQUAL "GD32F470ZGT6"
        OR NOT NEXUS_SELECTED_CLOCK_PROFILE STREQUAL "irc16"
        OR NOT NEXUS_BACKEND STREQUAL "baremetal"
        OR NEXUS_SELECTED_KINDS
        OR NOT "pin:PA0=key-up" IN_LIST NEXUS_BOARD_RESERVED_PINS
    )
        message(
            FATAL_ERROR
            "KEY_UP Deep-sleep requires the dedicated IRC16M PA0 assembly"
        )
    endif()
    add_library(nexus_gd32f470_stop STATIC EXCLUDE_FROM_ALL system/stop.c)
    target_include_directories(
        nexus_gd32f470_stop
        PUBLIC "${gd_engine}/include"
        PRIVATE "${gd_private}"
    )
    target_include_directories(
        nexus_gd32f470_stop
        SYSTEM
        PRIVATE ${gd_vendor_includes}
    )
    target_compile_definitions(nexus_gd32f470_stop PRIVATE ${gd_define})
    target_link_libraries(
        nexus_gd32f470_stop
        PUBLIC Nexus::ClockDomain
        PRIVATE
            Nexus::Platform
            Nexus::Arch
            Nexus::IO
            nexus_build_options
            nexus_owned_warnings
    )
    nexus_use_cmsis_core(nexus_gd32f470_stop)
    add_library(Nexus::GD32F470Stop ALIAS nexus_gd32f470_stop)
endif()

if("ctc_reference=running-lxtal32768" IN_LIST NEXUS_SELECTED_BOARD_HARDWARE)
    if(
        NOT NEXUS_EXACT_PART STREQUAL "GD32F470ZGT6"
        OR NOT NEXUS_SELECTED_CLOCK_PROFILE STREQUAL "irc16"
        OR NOT NEXUS_BACKEND STREQUAL "baremetal"
        OR NEXUS_SELECTED_KINDS
        OR NOT "pin:PC14=lxtal" IN_LIST NEXUS_BOARD_RESERVED_PINS
        OR NOT "pin:PC15=lxtal" IN_LIST NEXUS_BOARD_RESERVED_PINS
    )
        message(
            FATAL_ERROR
            "CTC requires the dedicated IRC16M and 32768 Hz crystal assembly"
        )
    endif()
    target_compile_definitions(
        ${gd_target}_startup_usage
        INTERFACE NX_GD32_CTC_SELECTED=1
    )
    add_library(nexus_gd32f470_ctc STATIC EXCLUDE_FROM_ALL system/ctc.c)
    target_include_directories(
        nexus_gd32f470_ctc
        PUBLIC "${gd_engine}/include"
        PRIVATE "${gd_private}"
    )
    target_include_directories(
        nexus_gd32f470_ctc
        SYSTEM
        PRIVATE ${gd_vendor_includes}
    )
    target_compile_definitions(nexus_gd32f470_ctc PRIVATE ${gd_define})
    target_link_libraries(
        nexus_gd32f470_ctc
        PUBLIC Nexus::Core
        PRIVATE Nexus::Arch Nexus::IO nexus_build_options nexus_owned_warnings
    )
    nexus_use_cmsis_core(nexus_gd32f470_ctc)
    add_library(Nexus::GD32F470Ctc ALIAS nexus_gd32f470_ctc)
endif()

set(gd_debug_usage "${gd_target}_startup_usage")
add_subdirectory("${gd_engine}/../common/debug" gd32_debug_hold)
